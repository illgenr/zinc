#include "daemon/DaemonConfig.hpp"

#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QMetaType>
#include <QSet>
#include <QSettings>

#include <optional>

#include "application/Endpoint.hpp"

namespace zinc::daemon {
namespace {

struct CliOverrides {
    std::optional<QString> workspace;
    std::optional<QString> configFile;
    std::optional<QString> stateDir;
    std::optional<QString> runtimeDir;
    std::optional<bool> syncEnabled;
    std::optional<QString> syncBind;
    std::optional<int> syncPort;
    std::optional<bool> syncDiscovery;
    std::optional<QString> syncDiscoveryBackend;
    std::optional<QString> deviceName;
    std::optional<QString> userName;
    std::optional<int> shutdownTimeoutMs;
    std::optional<QString> logLevel;
    std::optional<QString> initWorkspacePath;
    bool showHelp = false;
    bool showVersion = false;
};

DaemonConfigParseResult configError(const QString& message) {
    return DaemonConfigParseResult{false, kExitConfigError, {}, message};
}

bool parseStrictBool(const QVariant& value, bool* out) {
    if (value.metaType().id() == QMetaType::Bool) {
        *out = value.toBool();
        return true;
    }
    if (value.metaType().id() == QMetaType::Int || value.metaType().id() == QMetaType::LongLong) {
        const qint64 num = value.toLongLong();
        if (num == 0 || num == 1) {
            *out = (num == 1);
            return true;
        }
        return false;
    }
    if (value.metaType().id() == QMetaType::QStringList) {
        return false;
    }
    const QString text = value.toString().trimmed().toLower();
    if (text == QLatin1String("true") || text == QLatin1String("1") || text == QLatin1String("yes")) {
        *out = true;
        return true;
    }
    if (text == QLatin1String("false") || text == QLatin1String("0") || text == QLatin1String("no")) {
        *out = false;
        return true;
    }
    return false;
}

bool parseStrictInt(const QVariant& value, int* out) {
    if (value.metaType().id() == QMetaType::Int || value.metaType().id() == QMetaType::UInt) {
        *out = value.toInt();
        return true;
    }
    if (value.metaType().id() == QMetaType::LongLong) {
        bool ok = false;
        const int parsed = QString::number(value.toLongLong()).toInt(&ok);
        if (ok) {
            *out = parsed;
            return true;
        }
        return false;
    }
    if (value.metaType().id() == QMetaType::QStringList || value.metaType().id() == QMetaType::Bool) {
        return false;
    }
    const QString text = value.toString().trimmed();
    if (text.isEmpty()) {
        return false;
    }
    bool ok = false;
    const int parsed = text.toInt(&ok, 10);
    if (!ok) {
        return false;
    }
    *out = parsed;
    return true;
}

QString readIniString(const QVariant& value) {
    if (value.metaType().id() == QMetaType::QStringList) {
        return value.toStringList().join(QLatin1Char(','));
    }
    return value.toString();
}

bool readOptionValue(const QStringList& args, int& index, const QString& flag, QString* value, QString* error) {
    if (index + 1 >= args.size()) {
        *error = QStringLiteral("Option '%1' requires a value").arg(flag);
        return false;
    }
    const QString next = args.at(++index);
    if (next.trimmed().isEmpty()) {
        *error = QStringLiteral("Option '%1' requires a non-empty value").arg(flag);
        return false;
    }
    *value = next;
    return true;
}

bool splitEqualsOption(const QString& arg, const QString& prefix, QString* value, QString* error) {
    if (!arg.startsWith(prefix)) {
        return false;
    }
    const QString raw = arg.mid(prefix.size());
    if (raw.trimmed().isEmpty()) {
        *error = QStringLiteral("Option '%1' requires a non-empty value").arg(prefix.chopped(1));
        return true;
    }
    *value = raw;
    return true;
}

bool parseCliArguments(const QStringList& arguments, CliOverrides* out, QString* error) {
    for (int i = 0; i < arguments.size(); ++i) {
        const QString& arg = arguments.at(i);
        QString val;

        if (arg == QLatin1String("-h") || arg == QLatin1String("--help")) {
            out->showHelp = true;
            continue;
        }
        if (arg == QLatin1String("-v") || arg == QLatin1String("--version")) {
            out->showVersion = true;
            continue;
        }
        if (arg == QLatin1String("--sync")) {
            out->syncEnabled = true;
            continue;
        }
        if (arg == QLatin1String("--no-sync")) {
            out->syncEnabled = false;
            continue;
        }
        if (arg == QLatin1String("--sync-discovery")) {
            out->syncDiscovery = true;
            continue;
        }
        if (arg == QLatin1String("--no-sync-discovery")) {
            out->syncDiscovery = false;
            continue;
        }

        if (arg == QLatin1String("--workspace")) {
            if (!readOptionValue(arguments, i, arg, &val, error)) return false;
            out->workspace = val;
            continue;
        }
        if (splitEqualsOption(arg, QStringLiteral("--workspace="), &val, error)) {
            if (!error->isEmpty()) return false;
            out->workspace = val;
            continue;
        }

        if (arg == QLatin1String("--config")) {
            if (!readOptionValue(arguments, i, arg, &val, error)) return false;
            out->configFile = val;
            continue;
        }
        if (splitEqualsOption(arg, QStringLiteral("--config="), &val, error)) {
            if (!error->isEmpty()) return false;
            out->configFile = val;
            continue;
        }

        if (arg == QLatin1String("--state-dir")) {
            if (!readOptionValue(arguments, i, arg, &val, error)) return false;
            out->stateDir = val;
            continue;
        }
        if (splitEqualsOption(arg, QStringLiteral("--state-dir="), &val, error)) {
            if (!error->isEmpty()) return false;
            out->stateDir = val;
            continue;
        }

        if (arg == QLatin1String("--runtime-dir")) {
            if (!readOptionValue(arguments, i, arg, &val, error)) return false;
            out->runtimeDir = val;
            continue;
        }
        if (splitEqualsOption(arg, QStringLiteral("--runtime-dir="), &val, error)) {
            if (!error->isEmpty()) return false;
            out->runtimeDir = val;
            continue;
        }

        if (arg == QLatin1String("--sync-bind")) {
            if (!readOptionValue(arguments, i, arg, &val, error)) return false;
            out->syncBind = val;
            continue;
        }
        if (splitEqualsOption(arg, QStringLiteral("--sync-bind="), &val, error)) {
            if (!error->isEmpty()) return false;
            out->syncBind = val;
            continue;
        }

        if (arg == QLatin1String("--sync-port")) {
            if (!readOptionValue(arguments, i, arg, &val, error)) return false;
            int port = 0;
            if (!parseStrictInt(val, &port)) {
                *error = QStringLiteral("Invalid integer for --sync-port: '%1'").arg(val);
                return false;
            }
            out->syncPort = port;
            continue;
        }
        if (splitEqualsOption(arg, QStringLiteral("--sync-port="), &val, error)) {
            if (!error->isEmpty()) return false;
            int port = 0;
            if (!parseStrictInt(val, &port)) {
                *error = QStringLiteral("Invalid integer for --sync-port: '%1'").arg(val);
                return false;
            }
            out->syncPort = port;
            continue;
        }

        if (arg == QLatin1String("--sync-discovery-backend")) {
            if (!readOptionValue(arguments, i, arg, &val, error)) return false;
            out->syncDiscoveryBackend = val;
            continue;
        }
        if (splitEqualsOption(arg, QStringLiteral("--sync-discovery-backend="), &val, error)) {
            if (!error->isEmpty()) return false;
            out->syncDiscoveryBackend = val;
            continue;
        }

        if (arg == QLatin1String("--device-name")) {
            if (!readOptionValue(arguments, i, arg, &val, error)) return false;
            out->deviceName = val;
            continue;
        }
        if (splitEqualsOption(arg, QStringLiteral("--device-name="), &val, error)) {
            if (!error->isEmpty()) return false;
            out->deviceName = val;
            continue;
        }

        if (arg == QLatin1String("--user-name")) {
            if (!readOptionValue(arguments, i, arg, &val, error)) return false;
            out->userName = val;
            continue;
        }
        if (splitEqualsOption(arg, QStringLiteral("--user-name="), &val, error)) {
            if (!error->isEmpty()) return false;
            out->userName = val;
            continue;
        }

        if (arg == QLatin1String("--shutdown-timeout-ms")) {
            if (!readOptionValue(arguments, i, arg, &val, error)) return false;
            int ms = 0;
            if (!parseStrictInt(val, &ms)) {
                *error = QStringLiteral("Invalid integer for --shutdown-timeout-ms: '%1'").arg(val);
                return false;
            }
            out->shutdownTimeoutMs = ms;
            continue;
        }
        if (splitEqualsOption(arg, QStringLiteral("--shutdown-timeout-ms="), &val, error)) {
            if (!error->isEmpty()) return false;
            int ms = 0;
            if (!parseStrictInt(val, &ms)) {
                *error = QStringLiteral("Invalid integer for --shutdown-timeout-ms: '%1'").arg(val);
                return false;
            }
            out->shutdownTimeoutMs = ms;
            continue;
        }

        if (arg == QLatin1String("--log-level")) {
            if (!readOptionValue(arguments, i, arg, &val, error)) return false;
            out->logLevel = val;
            continue;
        }
        if (splitEqualsOption(arg, QStringLiteral("--log-level="), &val, error)) {
            if (!error->isEmpty()) return false;
            out->logLevel = val;
            continue;
        }

        if (arg == QLatin1String("--init-workspace")) {
            if (!readOptionValue(arguments, i, arg, &val, error)) return false;
            out->initWorkspacePath = val;
            continue;
        }
        if (splitEqualsOption(arg, QStringLiteral("--init-workspace="), &val, error)) {
            if (!error->isEmpty()) return false;
            out->initWorkspacePath = val;
            continue;
        }

        if (arg.startsWith(QLatin1Char('-'))) {
            *error = QStringLiteral("Unknown option: '%1'").arg(arg);
            return false;
        }
        *error = QStringLiteral("Unexpected positional argument: '%1'").arg(arg);
        return false;
    }
    return true;
}

const QSet<QString>& allowedIniKeys() {
    static const QSet<QString> keys{
        QStringLiteral("daemon/workspace"),
        QStringLiteral("daemon/stateDir"),
        QStringLiteral("daemon/runtimeDir"),
        QStringLiteral("daemon/shutdownTimeoutMs"),
        QStringLiteral("daemon/logLevel"),
        QStringLiteral("sync/enabled"),
        QStringLiteral("sync/deviceName"),
        QStringLiteral("sync/userName"),
        QStringLiteral("sync/bindAddress"),
        QStringLiteral("sync/port"),
        QStringLiteral("sync/allowPortFallback"),
        QStringLiteral("sync/discovery"),
        QStringLiteral("sync/discoveryBackend"),
        QStringLiteral("sync/autoSync"),
        QStringLiteral("sync/reconnectMinMs"),
        QStringLiteral("sync/reconnectMaxMs"),
        QStringLiteral("sync/pairingRequestTtlSec"),
        QStringLiteral("sync/maxPendingPairings"),
        QStringLiteral("sync/incomingDirectShares"),
    };
    return keys;
}

const QSet<QString>& allowedExportFields() {
    static const QSet<QString> fields{
        QStringLiteral("notebook"),
        QStringLiteral("directory"),
        QStringLiteral("format"),
        QStringLiteral("includeAttachments"),
        QStringLiteral("debounceMs"),
        QStringLiteral("exportOnStart"),
        QStringLiteral("enabled"),
    };
    return fields;
}

bool loadIniConfig(const QString& configPath, DaemonConfig* config, QString* error) {
    const QFileInfo info(configPath);
    if (!info.exists() || !info.isFile() || !info.isReadable()) {
        *error = QStringLiteral("Config file does not exist or is not a readable regular file: %1").arg(configPath);
        return false;
    }

    QSettings settings(configPath, QSettings::IniFormat);
    if (settings.status() != QSettings::NoError) {
        *error = QStringLiteral("Failed to parse config file: %1").arg(configPath);
        return false;
    }

    const auto& allowed = allowedIniKeys();
    const auto& exportFields = allowedExportFields();
    QSet<QString> exportRuleIdSet;
    const QStringList keys = settings.allKeys();
    for (const QString& key : keys) {
        const int slash = key.indexOf(QLatin1Char('/'));
        if (slash > 0) {
            const QString section = key.left(slash);
            const QString field = key.mid(slash + 1);
            if (section == QLatin1String("export") || section == QLatin1String("export.")) {
                *error = QStringLiteral("Export section must specify a rule id: [export.<id>]");
                return false;
            }
            if (section.startsWith(QLatin1String("export."))) {
                const QString ruleId = section.mid(7);
                if (!isValidExportRuleId(ruleId)) {
                    *error = QStringLiteral("Invalid export rule id '%1' in section '[%2]'").arg(ruleId, section);
                    return false;
                }
                if (!exportFields.contains(field)) {
                    *error = QStringLiteral("Unknown configuration key: '%1'").arg(key);
                    return false;
                }
                exportRuleIdSet.insert(ruleId);
                continue;
            }
        }
        if (!allowed.contains(key)) {
            *error = QStringLiteral("Unknown configuration key: '%1'").arg(key);
            return false;
        }
    }

    const auto readBoolKey = [&](const QString& key, bool* target) -> bool {
        if (!settings.contains(key)) return true;
        if (!parseStrictBool(settings.value(key), target)) {
            *error = QStringLiteral("Invalid boolean value for '%1'").arg(key);
            return false;
        }
        return true;
    };
    const auto readIntKey = [&](const QString& key, int* target) -> bool {
        if (!settings.contains(key)) return true;
        if (!parseStrictInt(settings.value(key), target)) {
            *error = QStringLiteral("Invalid integer value for '%1'").arg(key);
            return false;
        }
        return true;
    };
    const auto readStringKey = [&](const QString& key, QString* target) {
        if (settings.contains(key)) {
            *target = readIniString(settings.value(key));
        }
    };

    readStringKey(QStringLiteral("daemon/workspace"), &config->workspace);
    readStringKey(QStringLiteral("daemon/stateDir"), &config->stateDir);
    readStringKey(QStringLiteral("daemon/runtimeDir"), &config->runtimeDir);
    if (!readIntKey(QStringLiteral("daemon/shutdownTimeoutMs"), &config->shutdownTimeoutMs)) return false;
    readStringKey(QStringLiteral("daemon/logLevel"), &config->logLevel);

    if (!readBoolKey(QStringLiteral("sync/enabled"), &config->sync.enabled)) return false;
    readStringKey(QStringLiteral("sync/deviceName"), &config->sync.deviceName);
    readStringKey(QStringLiteral("sync/userName"), &config->sync.userName);
    readStringKey(QStringLiteral("sync/bindAddress"), &config->sync.bindAddress);
    if (!readIntKey(QStringLiteral("sync/port"), &config->sync.port)) return false;
    if (!readBoolKey(QStringLiteral("sync/allowPortFallback"), &config->sync.allowPortFallback)) return false;
    if (!readBoolKey(QStringLiteral("sync/discovery"), &config->sync.discovery)) return false;
    readStringKey(QStringLiteral("sync/discoveryBackend"), &config->sync.discoveryBackend);
    if (!readBoolKey(QStringLiteral("sync/autoSync"), &config->sync.autoSync)) return false;
    if (!readIntKey(QStringLiteral("sync/reconnectMinMs"), &config->sync.reconnectMinMs)) return false;
    if (!readIntKey(QStringLiteral("sync/reconnectMaxMs"), &config->sync.reconnectMaxMs)) return false;
    if (!readIntKey(QStringLiteral("sync/pairingRequestTtlSec"), &config->sync.pairingRequestTtlSec)) return false;
    if (!readIntKey(QStringLiteral("sync/maxPendingPairings"), &config->sync.maxPendingPairings)) return false;
    readStringKey(QStringLiteral("sync/incomingDirectShares"), &config->sync.incomingDirectShares);

    QStringList exportRuleIds = exportRuleIdSet.values();
    exportRuleIds.sort();
    for (const QString& ruleId : exportRuleIds) {
        const QString prefix = QStringLiteral("export.%1/").arg(ruleId);
        AutoExportRule rule;
        rule.id = ruleId;
        rule.source = AutoExportSource::Config;

        readStringKey(prefix + QStringLiteral("notebook"), &rule.notebook);
        rule.notebook = rule.notebook.trimmed();

        QString rawDir;
        readStringKey(prefix + QStringLiteral("directory"), &rawDir);
        rule.directory = normalizeExportDirectory(rawDir);

        const QString formatKey = prefix + QStringLiteral("format");
        if (settings.contains(formatKey)) {
            const QString rawFormat = readIniString(settings.value(formatKey));
            rule.format = normalizeExportFormat(rawFormat);
            if (rule.format.isEmpty()) {
                *error = QStringLiteral("Export rule '%1' has invalid format '%2' (expected html or markdown)")
                             .arg(ruleId, rawFormat);
                return false;
            }
        }

        if (!readBoolKey(prefix + QStringLiteral("includeAttachments"), &rule.includeAttachments)) return false;
        if (!readIntKey(prefix + QStringLiteral("debounceMs"), &rule.debounceMs)) return false;
        if (!readBoolKey(prefix + QStringLiteral("exportOnStart"), &rule.exportOnStart)) return false;
        if (!readBoolKey(prefix + QStringLiteral("enabled"), &rule.enabled)) return false;

        if (!validateAutoExportRule(rule, error)) {
            return false;
        }
        config->autoExports.append(std::move(rule));
    }

    config->configFile = info.canonicalFilePath().isEmpty() ? info.absoluteFilePath() : info.canonicalFilePath();
    return true;
}

bool hasInitContradictions(const CliOverrides& cli) {
    return cli.workspace.has_value()
        || cli.configFile.has_value()
        || cli.stateDir.has_value()
        || cli.runtimeDir.has_value()
        || cli.syncEnabled.has_value()
        || cli.syncBind.has_value()
        || cli.syncPort.has_value()
        || cli.syncDiscovery.has_value()
        || cli.syncDiscoveryBackend.has_value()
        || cli.deviceName.has_value()
        || cli.userName.has_value()
        || cli.shutdownTimeoutMs.has_value()
        || cli.logLevel.has_value();
}

} // namespace

QString resolveDefaultWorkspacePath(QString* error) {
    const QString xdgData = qEnvironmentVariable("XDG_DATA_HOME").trimmed();
    if (!xdgData.isEmpty() && QDir::isAbsolutePath(xdgData)) {
        return QDir(QDir::cleanPath(xdgData)).filePath(QStringLiteral("zincd/workspace"));
    }
    const QString home = qEnvironmentVariable("HOME").trimmed();
    if (!home.isEmpty() && QDir::isAbsolutePath(home)) {
        return QDir(QDir::cleanPath(home)).filePath(QStringLiteral(".local/share/zincd/workspace"));
    }
    if (error) {
        *error = QStringLiteral(
            "Cannot resolve default workspace: set XDG_DATA_HOME or HOME to an absolute path, or pass --workspace");
    }
    return {};
}

QString resolveRuntimeDirectory(const QString& overrideBase) {
    const QString trimmed = overrideBase.trimmed();
    if (trimmed.isEmpty()) {
        return zinc::application::endpoint::runtimeDirectory();
    }
    const QString absBase = QDir::cleanPath(QFileInfo(trimmed).absoluteFilePath());
    return QDir(absBase).filePath(QStringLiteral("zinc-api"));
}

QString daemonUsageText() {
    return QStringLiteral(
        "Usage: zincd [options]\n"
        "\n"
        "Options:\n"
        "  --workspace <path>               Path to Zinc workspace directory\n"
        "                                   (default: $XDG_DATA_HOME/zincd/workspace or\n"
        "                                   $HOME/.local/share/zincd/workspace)\n"
        "  --config <path>                  Path to INI configuration file\n"
        "  --state-dir <path>               Directory for daemon identity and sync state\n"
        "  --runtime-dir <path>             Base runtime directory for local sockets\n"
        "  --sync / --no-sync               Enable or disable peer sync (default: disabled)\n"
        "  --sync-bind <addr>               Sync listener IP address (default: 0.0.0.0)\n"
        "  --sync-port <port>               Sync listener port 0..65535 (default: 47888)\n"
        "  --sync-discovery / --no-sync-discovery\n"
        "                                   Enable or disable peer discovery (default: disabled)\n"
        "  --sync-discovery-backend <auto|udp|mdns>\n"
        "                                   Discovery backend selection\n"
        "  --device-name <name>             Device name advertised to sync peers\n"
        "  --user-name <name>               User name shared contacts see for this daemon\n"
        "  --shutdown-timeout-ms <ms>       Graceful shutdown timeout >= 100 (default: 15000)\n"
        "  --log-level <debug|info|warning|error>\n"
        "                                   Log verbosity level (default: info)\n"
        "  --init-workspace <path>          Initialize a new workspace directory and exit\n"
        "  -h, --help                       Show this help message\n"
        "  -v, --version                    Show version information\n");
}

DaemonConfigParseResult parseDaemonConfig(const QStringList& arguments) {
    CliOverrides cli;
    QString error;
    if (!parseCliArguments(arguments, &cli, &error)) {
        return configError(error);
    }

    DaemonConfig config;
    config.showHelp = cli.showHelp;
    config.showVersion = cli.showVersion;
    if (config.showHelp || config.showVersion) {
        return DaemonConfigParseResult{true, kExitOk, config, {}};
    }

    if (!qEnvironmentVariable("ZINC_DB_PATH").trimmed().isEmpty()) {
        return configError(QStringLiteral("ZINC_DB_PATH cannot be set when running zincd"));
    }
    if (!qEnvironmentVariable("ZINC_ATTACHMENTS_DIR").trimmed().isEmpty()) {
        return configError(QStringLiteral("ZINC_ATTACHMENTS_DIR cannot be set when running zincd"));
    }
    if (qEnvironmentVariable("ZINC_API_DISABLE") == QLatin1String("1")) {
        return configError(QStringLiteral("ZINC_API_DISABLE=1 is incompatible with zincd"));
    }

    if (cli.initWorkspacePath.has_value()) {
        if (hasInitContradictions(cli)) {
            return configError(QStringLiteral("--init-workspace cannot be combined with daemon runtime options"));
        }
        config.initWorkspacePath = zinc::application::endpoint::canonicalWorkspacePath(*cli.initWorkspacePath);
        if (config.initWorkspacePath.isEmpty()) {
            return configError(QStringLiteral("--init-workspace requires a valid path"));
        }
        return DaemonConfigParseResult{true, kExitOk, config, {}};
    }

    if (cli.configFile.has_value()) {
        if (!loadIniConfig(*cli.configFile, &config, &error)) {
            return configError(error);
        }
    }

    if (cli.workspace.has_value()) config.workspace = *cli.workspace;
    if (cli.stateDir.has_value()) config.stateDir = *cli.stateDir;
    if (cli.runtimeDir.has_value()) config.runtimeDir = *cli.runtimeDir;
    if (cli.syncEnabled.has_value()) config.sync.enabled = *cli.syncEnabled;
    if (cli.syncBind.has_value()) config.sync.bindAddress = *cli.syncBind;
    if (cli.syncPort.has_value()) config.sync.port = *cli.syncPort;
    if (cli.syncDiscovery.has_value()) config.sync.discovery = *cli.syncDiscovery;
    if (cli.syncDiscoveryBackend.has_value()) config.sync.discoveryBackend = *cli.syncDiscoveryBackend;
    if (cli.deviceName.has_value()) config.sync.deviceName = *cli.deviceName;
    if (cli.userName.has_value()) config.sync.userName = cli.userName->trimmed();
    if (cli.shutdownTimeoutMs.has_value()) config.shutdownTimeoutMs = *cli.shutdownTimeoutMs;
    if (cli.logLevel.has_value()) config.logLevel = *cli.logLevel;

    if (config.workspace.trimmed().isEmpty()) {
        QString wsError;
        const QString defaultWs = resolveDefaultWorkspacePath(&wsError);
        if (defaultWs.isEmpty()) {
            return configError(wsError);
        }
        config.workspace = defaultWs;
        config.usedDefaultWorkspace = true;
    } else {
        config.usedDefaultWorkspace = false;
    }
    config.workspace = zinc::application::endpoint::canonicalWorkspacePath(config.workspace);

    config.sync.bindAddress = config.sync.bindAddress.trimmed();
    QHostAddress bindAddr;
    if (!bindAddr.setAddress(config.sync.bindAddress)) {
        return configError(QStringLiteral("Invalid sync bind address: '%1'").arg(config.sync.bindAddress));
    }
    if (config.sync.port < 0 || config.sync.port > 65535) {
        return configError(QStringLiteral("Sync port must be between 0 and 65535 (got %1)").arg(config.sync.port));
    }
    if (config.shutdownTimeoutMs < 100) {
        return configError(QStringLiteral("shutdownTimeoutMs must be >= 100 (got %1)").arg(config.shutdownTimeoutMs));
    }
    if (config.sync.reconnectMinMs < 100) {
        return configError(QStringLiteral("sync/reconnectMinMs must be >= 100 (got %1)").arg(config.sync.reconnectMinMs));
    }
    if (config.sync.reconnectMaxMs < config.sync.reconnectMinMs) {
        return configError(QStringLiteral("sync/reconnectMaxMs (%1) must be >= sync/reconnectMinMs (%2)")
                               .arg(config.sync.reconnectMaxMs)
                               .arg(config.sync.reconnectMinMs));
    }
    if (config.sync.pairingRequestTtlSec < 10) {
        return configError(QStringLiteral("sync/pairingRequestTtlSec must be >= 10 (got %1)")
                               .arg(config.sync.pairingRequestTtlSec));
    }
    if (config.sync.maxPendingPairings < 1) {
        return configError(QStringLiteral("sync/maxPendingPairings must be >= 1 (got %1)")
                               .arg(config.sync.maxPendingPairings));
    }

    config.sync.incomingDirectShares = config.sync.incomingDirectShares.trimmed();
    if (config.sync.incomingDirectShares != QLatin1String("reject")
        && config.sync.incomingDirectShares != QLatin1String("queue")) {
        return configError(QStringLiteral("sync/incomingDirectShares must be 'reject' or 'queue' (got '%1')")
                               .arg(config.sync.incomingDirectShares));
    }

    config.logLevel = config.logLevel.trimmed().toLower();
    if (config.logLevel != QLatin1String("debug")
        && config.logLevel != QLatin1String("info")
        && config.logLevel != QLatin1String("warning")
        && config.logLevel != QLatin1String("error")) {
        return configError(QStringLiteral("Invalid log level '%1' (expected debug, info, warning, or error)")
                               .arg(config.logLevel));
    }

    config.sync.discoveryBackend = config.sync.discoveryBackend.trimmed().toLower();
    if (!config.sync.discoveryBackend.isEmpty()
        && config.sync.discoveryBackend != QLatin1String("auto")
        && config.sync.discoveryBackend != QLatin1String("udp")
        && config.sync.discoveryBackend != QLatin1String("mdns")
        && config.sync.discoveryBackend != QLatin1String("avahi")) {
        return configError(QStringLiteral("Invalid discovery backend '%1' (expected auto, udp, mdns, or avahi)")
                               .arg(config.sync.discoveryBackend));
    }

    config.stateDir = config.stateDir.trimmed();
    if (config.stateDir.isEmpty()) {
        const QString envState = qEnvironmentVariable("STATE_DIRECTORY").trimmed();
        if (!envState.isEmpty()) {
            config.stateDir = QDir::cleanPath(QFileInfo(envState).absoluteFilePath());
        } else {
            config.stateDir = QDir(config.workspace).filePath(QStringLiteral(".zinc/local"));
        }
    } else {
        config.stateDir = QDir::cleanPath(QFileInfo(config.stateDir).absoluteFilePath());
    }
    config.sync.stateDir = config.stateDir;

    config.runtimeDir = resolveRuntimeDirectory(config.runtimeDir);

    for (auto& rule : config.autoExports) {
        rule.directory = normalizeExportDirectory(rule.directory);
        rule.format = normalizeExportFormat(rule.format);
        if (!validateAutoExportRule(rule, &error)) {
            return configError(error);
        }
        if (!validateAutoExportDirectorySafety(
                rule.directory, config.workspace, config.stateDir, config.runtimeDir, &error)) {
            return configError(error);
        }
    }
    if (!validateRuleDirectoryUniqueness(config.autoExports, &error)) {
        return configError(error);
    }

    return DaemonConfigParseResult{true, kExitOk, config, {}};
}

} // namespace zinc::daemon
