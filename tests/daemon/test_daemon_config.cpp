#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QFileInfo>
#include <QTemporaryDir>

#include <utility>
#include <vector>

#include "application/Endpoint.hpp"
#include "daemon/DaemonConfig.hpp"

namespace {

using namespace zinc::daemon;
namespace ep = zinc::application::endpoint;

class ScopedEnv {
public:
    void set(const char* name, const QString& value) {
        save(name);
        qputenv(name, value.toUtf8());
    }

    void unset(const char* name) {
        save(name);
        qunsetenv(name);
    }

    ~ScopedEnv() {
        for (auto it = saved_.rbegin(); it != saved_.rend(); ++it) {
            if (it->had) {
                qputenv(it->name, it->value.toUtf8());
            } else {
                qunsetenv(it->name);
            }
        }
    }

private:
    void save(const char* name) {
        saved_.push_back({name, qEnvironmentVariableIsSet(name), qEnvironmentVariable(name)});
    }

    struct Entry {
        const char* name;
        bool had;
        QString value;
    };
    std::vector<Entry> saved_;
};

QString writeIniFile(const QTemporaryDir& dir, const QString& fileName, const QString& contents) {
    const QString path = dir.filePath(fileName);
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    REQUIRE(file.write(contents.toUtf8()) == contents.toUtf8().size());
    file.close();
    return path;
}

} // namespace

TEST_CASE("DaemonConfig: defaults", "[daemon][config]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    ScopedEnv env;
    env.unset("STATE_DIRECTORY");

    const QString ws = dir.filePath(QStringLiteral("ws"));
    const auto res = parseDaemonConfig({QStringLiteral("--workspace"), ws});
    REQUIRE(res.ok);
    REQUIRE(res.exitCode == kExitOk);

    const DaemonConfig& cfg = res.config;
    CHECK(cfg.workspace == ep::canonicalWorkspacePath(ws));
    CHECK(cfg.sync.enabled == false);
    CHECK(cfg.sync.discovery == false);
    CHECK(cfg.sync.bindAddress == QStringLiteral("0.0.0.0"));
    CHECK(cfg.sync.port == 47888);
    CHECK(cfg.sync.allowPortFallback == false);
    CHECK(cfg.sync.autoSync == true);
    CHECK(cfg.sync.incomingDirectShares == QStringLiteral("reject"));
    CHECK(cfg.shutdownTimeoutMs == 15000);
    CHECK(cfg.logLevel == QStringLiteral("info"));
    CHECK(cfg.stateDir == QDir(cfg.workspace).filePath(QStringLiteral(".zinc/local")));
}

TEST_CASE("DaemonConfig: INI overrides defaults and CLI overrides INI", "[daemon][config]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    ScopedEnv env;
    env.unset("STATE_DIRECTORY");

    const QString iniWs = dir.filePath(QStringLiteral("ini-ws"));
    const QString cliWs = dir.filePath(QStringLiteral("cli-ws"));
    const QString iniState = dir.filePath(QStringLiteral("ini-state"));
    const QString cliState = dir.filePath(QStringLiteral("cli-state"));
    const QString iniRuntime = dir.filePath(QStringLiteral("ini-runtime"));
    const QString cliRuntime = dir.filePath(QStringLiteral("cli-runtime"));

    const QString iniPath = writeIniFile(dir, QStringLiteral("daemon.ini"), QStringLiteral(
        "[daemon]\n"
        "workspace=%1\n"
        "stateDir=%2\n"
        "runtimeDir=%3\n"
        "shutdownTimeoutMs=9000\n"
        "logLevel=warning\n"
        "\n"
        "[sync]\n"
        "enabled=true\n"
        "deviceName=IniNode\n"
        "bindAddress=127.0.0.1\n"
        "port=49000\n"
        "allowPortFallback=true\n"
        "discovery=true\n"
        "discoveryBackend=udp\n"
        "autoSync=false\n"
        "reconnectMinMs=500\n"
        "reconnectMaxMs=4000\n"
        "pairingRequestTtlSec=120\n"
        "maxPendingPairings=8\n"
        "incomingDirectShares=queue\n"
        "userName=Ini User\n")
        .arg(iniWs, iniState, iniRuntime));

    // INI overrides defaults.
    const auto iniRes = parseDaemonConfig({QStringLiteral("--config"), iniPath});
    REQUIRE(iniRes.ok);
    CHECK(iniRes.config.workspace == ep::canonicalWorkspacePath(iniWs));
    CHECK(iniRes.config.stateDir == QDir::cleanPath(QFileInfo(iniState).absoluteFilePath()));
    CHECK(iniRes.config.runtimeDir == QDir(QDir::cleanPath(QFileInfo(iniRuntime).absoluteFilePath())).filePath(QStringLiteral("zinc-api")));
    CHECK(iniRes.config.shutdownTimeoutMs == 9000);
    CHECK(iniRes.config.logLevel == QStringLiteral("warning"));
    CHECK(iniRes.config.sync.enabled == true);
    CHECK(iniRes.config.sync.deviceName == QStringLiteral("IniNode"));
    CHECK(iniRes.config.sync.bindAddress == QStringLiteral("127.0.0.1"));
    CHECK(iniRes.config.sync.port == 49000);
    CHECK(iniRes.config.sync.allowPortFallback == true);
    CHECK(iniRes.config.sync.discovery == true);
    CHECK(iniRes.config.sync.discoveryBackend == QStringLiteral("udp"));
    CHECK(iniRes.config.sync.autoSync == false);
    CHECK(iniRes.config.sync.reconnectMinMs == 500);
    CHECK(iniRes.config.sync.reconnectMaxMs == 4000);
    CHECK(iniRes.config.sync.pairingRequestTtlSec == 120);
    CHECK(iniRes.config.sync.maxPendingPairings == 8);
    CHECK(iniRes.config.sync.incomingDirectShares == QStringLiteral("queue"));
    CHECK(iniRes.config.sync.userName == QStringLiteral("Ini User"));

    // CLI overrides INI (testing both `--flag value` and `--flag=value` forms).
    const auto cliRes = parseDaemonConfig({
        QStringLiteral("--config=%1").arg(iniPath),
        QStringLiteral("--workspace"), cliWs,
        QStringLiteral("--state-dir=%1").arg(cliState),
        QStringLiteral("--runtime-dir"), cliRuntime,
        QStringLiteral("--no-sync"),
        QStringLiteral("--sync-bind=::1"),
        QStringLiteral("--sync-port=0"),
        QStringLiteral("--no-sync-discovery"),
        QStringLiteral("--sync-discovery-backend=mdns"),
        QStringLiteral("--device-name=CliNode"),
        QStringLiteral("--shutdown-timeout-ms=5000"),
        QStringLiteral("--log-level=debug"),
    });
    REQUIRE(cliRes.ok);
    CHECK(cliRes.config.workspace == ep::canonicalWorkspacePath(cliWs));
    CHECK(cliRes.config.stateDir == QDir::cleanPath(QFileInfo(cliState).absoluteFilePath()));
    CHECK(cliRes.config.runtimeDir == QDir(QDir::cleanPath(QFileInfo(cliRuntime).absoluteFilePath())).filePath(QStringLiteral("zinc-api")));
    CHECK(cliRes.config.shutdownTimeoutMs == 5000);
    CHECK(cliRes.config.logLevel == QStringLiteral("debug"));
    CHECK(cliRes.config.sync.enabled == false);
    CHECK(cliRes.config.sync.deviceName == QStringLiteral("CliNode"));
    CHECK(cliRes.config.sync.bindAddress == QStringLiteral("::1"));
    CHECK(cliRes.config.sync.port == 0);
    CHECK(cliRes.config.sync.discovery == false);
    CHECK(cliRes.config.sync.discoveryBackend == QStringLiteral("mdns"));
}

TEST_CASE("DaemonConfig: strict unknown key and section rejection", "[daemon][config]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));

    SECTION("unknown key in [daemon]") {
        const QString ini = writeIniFile(dir, QStringLiteral("bad_key.ini"),
                                         QStringLiteral("[daemon]\nworkspace=%1\nbogusKey=true\n").arg(ws));
        const auto res = parseDaemonConfig({QStringLiteral("--config"), ini});
        CHECK_FALSE(res.ok);
        CHECK(res.exitCode == kExitConfigError);
        CHECK(kExitConfigError == 2);
    }

    SECTION("unknown section") {
        const QString ini = writeIniFile(dir, QStringLiteral("bad_section.ini"),
                                         QStringLiteral("[daemon]\nworkspace=%1\n[extra]\nfoo=bar\n").arg(ws));
        const auto res = parseDaemonConfig({QStringLiteral("--config"), ini});
        CHECK_FALSE(res.ok);
        CHECK(res.exitCode == kExitConfigError);
    }

    SECTION("missing or unreadable config file") {
        const auto res = parseDaemonConfig({QStringLiteral("--config"), dir.filePath(QStringLiteral("missing.ini"))});
        CHECK_FALSE(res.ok);
        CHECK(res.exitCode == kExitConfigError);
    }

    SECTION("unknown CLI option and unexpected positional argument") {
        const auto optRes = parseDaemonConfig({QStringLiteral("--workspace"), ws, QStringLiteral("--bogus")});
        CHECK_FALSE(optRes.ok);
        CHECK(optRes.exitCode == kExitConfigError);

        const auto posRes = parseDaemonConfig({QStringLiteral("--workspace"), ws, QStringLiteral("extra")});
        CHECK_FALSE(posRes.ok);
        CHECK(posRes.exitCode == kExitConfigError);
    }
}

TEST_CASE("DaemonConfig: validation of booleans, ports, addresses, log levels, and ranges", "[daemon][config]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));

    SECTION("port 0 is allowed for ephemeral port") {
        const auto cliZero = parseDaemonConfig({QStringLiteral("--workspace"), ws, QStringLiteral("--sync-port"), QStringLiteral("0")});
        REQUIRE(cliZero.ok);
        CHECK(cliZero.config.sync.port == 0);

        const QString ini = writeIniFile(dir, QStringLiteral("port_zero.ini"),
                                         QStringLiteral("[daemon]\nworkspace=%1\n[sync]\nport=0\n").arg(ws));
        const auto iniZero = parseDaemonConfig({QStringLiteral("--config"), ini});
        REQUIRE(iniZero.ok);
        CHECK(iniZero.config.sync.port == 0);
    }

    SECTION("invalid ports fail with kExitConfigError") {
        for (const QString& badPort : {QStringLiteral("65536"), QStringLiteral("-1"), QStringLiteral("abc")}) {
            const auto cliBad = parseDaemonConfig({QStringLiteral("--workspace"), ws, QStringLiteral("--sync-port"), badPort});
            CHECK_FALSE(cliBad.ok);
            CHECK(cliBad.exitCode == kExitConfigError);

            const QString ini = writeIniFile(dir, QStringLiteral("bad_port.ini"),
                                             QStringLiteral("[daemon]\nworkspace=%1\n[sync]\nport=%2\n").arg(ws, badPort));
            const auto iniBad = parseDaemonConfig({QStringLiteral("--config"), ini});
            CHECK_FALSE(iniBad.ok);
            CHECK(iniBad.exitCode == kExitConfigError);
        }
    }

    SECTION("invalid boolean in INI fails with kExitConfigError") {
        const QString ini = writeIniFile(dir, QStringLiteral("bad_bool.ini"),
                                         QStringLiteral("[daemon]\nworkspace=%1\n[sync]\nenabled=maybe\n").arg(ws));
        const auto res = parseDaemonConfig({QStringLiteral("--config"), ini});
        CHECK_FALSE(res.ok);
        CHECK(res.exitCode == kExitConfigError);
    }

    SECTION("invalid bindAddress fails with kExitConfigError") {
        const auto res = parseDaemonConfig({QStringLiteral("--workspace"), ws, QStringLiteral("--sync-bind"), QStringLiteral("not-an-ip")});
        CHECK_FALSE(res.ok);
        CHECK(res.exitCode == kExitConfigError);
    }

    SECTION("invalid logLevel fails with kExitConfigError") {
        const auto res = parseDaemonConfig({QStringLiteral("--workspace"), ws, QStringLiteral("--log-level"), QStringLiteral("trace")});
        CHECK_FALSE(res.ok);
        CHECK(res.exitCode == kExitConfigError);
    }

    SECTION("reconnectMaxMs < reconnectMinMs fails with kExitConfigError") {
        const QString ini = writeIniFile(dir, QStringLiteral("bad_reconnect.ini"),
                                         QStringLiteral("[daemon]\nworkspace=%1\n[sync]\nreconnectMinMs=5000\nreconnectMaxMs=1000\n").arg(ws));
        const auto res = parseDaemonConfig({QStringLiteral("--config"), ini});
        CHECK_FALSE(res.ok);
        CHECK(res.exitCode == kExitConfigError);
    }

    SECTION("other range and enum validations") {
        const auto badTimeout = parseDaemonConfig({QStringLiteral("--workspace"), ws, QStringLiteral("--shutdown-timeout-ms"), QStringLiteral("50")});
        CHECK_FALSE(badTimeout.ok);
        CHECK(badTimeout.exitCode == kExitConfigError);

        const auto badBackend = parseDaemonConfig({QStringLiteral("--workspace"), ws, QStringLiteral("--sync-discovery-backend"), QStringLiteral("dns")});
        CHECK_FALSE(badBackend.ok);
        CHECK(badBackend.exitCode == kExitConfigError);

        const QString badSharesIni = writeIniFile(dir, QStringLiteral("bad_shares.ini"),
                                                  QStringLiteral("[daemon]\nworkspace=%1\n[sync]\nincomingDirectShares=accept\n").arg(ws));
        const auto badShares = parseDaemonConfig({QStringLiteral("--config"), badSharesIni});
        CHECK_FALSE(badShares.ok);
        CHECK(badShares.exitCode == kExitConfigError);
    }
}

TEST_CASE("DaemonConfig: environment contradictions fail with kExitConfigError", "[daemon][config]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));

    SECTION("ZINC_DB_PATH rejected") {
        ScopedEnv env;
        env.set("ZINC_DB_PATH", dir.filePath(QStringLiteral("legacy.db")));
        const auto res = parseDaemonConfig({QStringLiteral("--workspace"), ws});
        CHECK_FALSE(res.ok);
        CHECK(res.exitCode == kExitConfigError);
    }

    SECTION("ZINC_ATTACHMENTS_DIR rejected") {
        ScopedEnv env;
        env.set("ZINC_ATTACHMENTS_DIR", dir.filePath(QStringLiteral("att")));
        const auto res = parseDaemonConfig({QStringLiteral("--workspace"), ws});
        CHECK_FALSE(res.ok);
        CHECK(res.exitCode == kExitConfigError);
    }

    SECTION("ZINC_API_DISABLE=1 rejected") {
        ScopedEnv env;
        env.set("ZINC_API_DISABLE", QStringLiteral("1"));
        const auto res = parseDaemonConfig({QStringLiteral("--workspace"), ws});
        CHECK_FALSE(res.ok);
        CHECK(res.exitCode == kExitConfigError);
    }
}

TEST_CASE("DaemonConfig: stateDir precedence and resolveRuntimeDirectory", "[daemon][config]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString ws = dir.filePath(QStringLiteral("ws"));
    const QString envState = dir.filePath(QStringLiteral("env-state"));
    const QString iniState = dir.filePath(QStringLiteral("ini-state"));
    const QString cliState = dir.filePath(QStringLiteral("cli-state"));
    const QString iniPath = writeIniFile(dir, QStringLiteral("state.ini"),
                                         QStringLiteral("[daemon]\nworkspace=%1\nstateDir=%2\n").arg(ws, iniState));

    {
        ScopedEnv env;
        env.unset("STATE_DIRECTORY");
        const auto res = parseDaemonConfig({QStringLiteral("--workspace"), ws});
        REQUIRE(res.ok);
        CHECK(res.config.stateDir == QDir(ep::canonicalWorkspacePath(ws)).filePath(QStringLiteral(".zinc/local")));
    }

    {
        ScopedEnv env;
        env.set("STATE_DIRECTORY", envState);
        const auto res = parseDaemonConfig({QStringLiteral("--workspace"), ws});
        REQUIRE(res.ok);
        CHECK(res.config.stateDir == QDir::cleanPath(QFileInfo(envState).absoluteFilePath()));

        const auto iniWins = parseDaemonConfig({QStringLiteral("--config"), iniPath});
        REQUIRE(iniWins.ok);
        CHECK(iniWins.config.stateDir == QDir::cleanPath(QFileInfo(iniState).absoluteFilePath()));

        const auto cliWins = parseDaemonConfig({QStringLiteral("--config"), iniPath, QStringLiteral("--state-dir"), cliState});
        REQUIRE(cliWins.ok);
        CHECK(cliWins.config.stateDir == QDir::cleanPath(QFileInfo(cliState).absoluteFilePath()));
    }

    CHECK(resolveRuntimeDirectory(QString()) == ep::runtimeDirectory());
    const QString customBase = dir.filePath(QStringLiteral("custom-rt"));
    CHECK(resolveRuntimeDirectory(customBase) == QDir(QDir::cleanPath(QFileInfo(customBase).absoluteFilePath())).filePath(QStringLiteral("zinc-api")));
}

TEST_CASE("DaemonConfig: --help, --version, --init-workspace, and missing --workspace", "[daemon][config]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());

    const auto helpRes = parseDaemonConfig({QStringLiteral("--help")});
    REQUIRE(helpRes.ok);
    CHECK(helpRes.exitCode == kExitOk);
    CHECK(helpRes.config.showHelp);
    CHECK_FALSE(daemonUsageText().isEmpty());

    const auto shortHelpRes = parseDaemonConfig({QStringLiteral("-h")});
    REQUIRE(shortHelpRes.ok);
    CHECK(shortHelpRes.config.showHelp);

    const auto verRes = parseDaemonConfig({QStringLiteral("--version")});
    REQUIRE(verRes.ok);
    CHECK(verRes.exitCode == kExitOk);
    CHECK(verRes.config.showVersion);

    const QString initPath = dir.filePath(QStringLiteral("new-ws"));
    const auto initRes = parseDaemonConfig({QStringLiteral("--init-workspace"), initPath});
    REQUIRE(initRes.ok);
    CHECK(initRes.exitCode == kExitOk);
    CHECK(initRes.config.initWorkspacePath == ep::canonicalWorkspacePath(initPath));

    const auto initConflict = parseDaemonConfig({
        QStringLiteral("--init-workspace"), initPath,
        QStringLiteral("--workspace"), initPath,
    });
    CHECK_FALSE(initConflict.ok);
    CHECK(initConflict.exitCode == kExitConfigError);

    const auto defaultWsRes = parseDaemonConfig({});
    REQUIRE(defaultWsRes.ok);
    CHECK(defaultWsRes.exitCode == kExitOk);
    CHECK(defaultWsRes.config.usedDefaultWorkspace);
}

TEST_CASE("DaemonConfig: default workspace resolution and precedence", "[daemon][config]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());

    const QString xdgData = dir.filePath(QStringLiteral("xdg-data"));
    const QString homeDir = dir.filePath(QStringLiteral("home"));

    SECTION("resolveDefaultWorkspacePath prefers absolute XDG_DATA_HOME") {
        ScopedEnv env;
        env.set("XDG_DATA_HOME", xdgData);
        env.set("HOME", homeDir);

        QString err;
        const QString resolved = resolveDefaultWorkspacePath(&err);
        CHECK(err.isEmpty());
        CHECK(resolved == QDir(QDir::cleanPath(xdgData)).filePath(QStringLiteral("zincd/workspace")));
    }

    SECTION("resolveDefaultWorkspacePath falls back to HOME when XDG_DATA_HOME is unset, empty, or relative") {
        for (int mode = 0; mode < 3; ++mode) {
            ScopedEnv env;
            env.set("HOME", homeDir);
            if (mode == 0) {
                env.unset("XDG_DATA_HOME");
            } else if (mode == 1) {
                env.set("XDG_DATA_HOME", QString());
            } else {
                env.set("XDG_DATA_HOME", QStringLiteral("relative/xdg-data"));
            }

            QString err;
            const QString resolved = resolveDefaultWorkspacePath(&err);
            CHECK(err.isEmpty());
            CHECK(resolved == QDir(QDir::cleanPath(homeDir)).filePath(QStringLiteral(".local/share/zincd/workspace")));
        }
    }

    SECTION("resolveDefaultWorkspacePath fails when neither XDG_DATA_HOME nor HOME is usable") {
        ScopedEnv env;
        env.unset("XDG_DATA_HOME");
        env.unset("HOME");

        QString err;
        CHECK(resolveDefaultWorkspacePath(&err).isEmpty());
        CHECK_FALSE(err.isEmpty());

        env.set("XDG_DATA_HOME", QStringLiteral("relative/path"));
        env.set("HOME", QStringLiteral("relative/home"));
        err.clear();
        CHECK(resolveDefaultWorkspacePath(&err).isEmpty());
        CHECK_FALSE(err.isEmpty());
    }

    SECTION("parseDaemonConfig({}) uses default workspace with sync disabled") {
        ScopedEnv env;
        env.unset("STATE_DIRECTORY");
        env.set("XDG_DATA_HOME", xdgData);
        env.set("HOME", homeDir);

        const auto res = parseDaemonConfig({});
        REQUIRE(res.ok);
        CHECK(res.exitCode == kExitOk);
        const QString expectedWs = ep::canonicalWorkspacePath(
            QDir(QDir::cleanPath(xdgData)).filePath(QStringLiteral("zincd/workspace")));
        CHECK(res.config.usedDefaultWorkspace);
        CHECK(res.config.workspace == expectedWs);
        CHECK(res.config.sync.enabled == false);
        CHECK(res.config.sync.discovery == false);
        CHECK(res.config.stateDir == QDir(expectedWs).filePath(QStringLiteral(".zinc/local")));
    }

    SECTION("parseDaemonConfig({}) fails with kExitConfigError when XDG_DATA_HOME and HOME are unset or empty") {
        ScopedEnv env;
        env.unset("XDG_DATA_HOME");
        env.unset("HOME");
        const auto unsetRes = parseDaemonConfig({});
        CHECK_FALSE(unsetRes.ok);
        CHECK(unsetRes.exitCode == kExitConfigError);

        env.set("XDG_DATA_HOME", QString());
        env.set("HOME", QString());
        const auto emptyRes = parseDaemonConfig({});
        CHECK_FALSE(emptyRes.ok);
        CHECK(emptyRes.exitCode == kExitConfigError);
    }

    SECTION("explicit precedence: --workspace > INI daemon/workspace > default") {
        ScopedEnv env;
        env.unset("STATE_DIRECTORY");
        env.set("XDG_DATA_HOME", xdgData);
        env.set("HOME", homeDir);

        const QString iniWs = dir.filePath(QStringLiteral("ini-ws"));
        const QString cliWs = dir.filePath(QStringLiteral("cli-ws"));
        const QString iniPath = writeIniFile(dir, QStringLiteral("precedence.ini"),
                                             QStringLiteral("[daemon]\nworkspace=%1\n").arg(iniWs));

        const auto iniRes = parseDaemonConfig({QStringLiteral("--config"), iniPath});
        REQUIRE(iniRes.ok);
        CHECK_FALSE(iniRes.config.usedDefaultWorkspace);
        CHECK(iniRes.config.workspace == ep::canonicalWorkspacePath(iniWs));

        const auto cliRes = parseDaemonConfig({QStringLiteral("--config"), iniPath, QStringLiteral("--workspace"), cliWs});
        REQUIRE(cliRes.ok);
        CHECK_FALSE(cliRes.config.usedDefaultWorkspace);
        CHECK(cliRes.config.workspace == ep::canonicalWorkspacePath(cliWs));

        const auto cliOnlyRes = parseDaemonConfig({QStringLiteral("--workspace"), cliWs});
        REQUIRE(cliOnlyRes.ok);
        CHECK_FALSE(cliOnlyRes.config.usedDefaultWorkspace);
        CHECK(cliOnlyRes.config.workspace == ep::canonicalWorkspacePath(cliWs));
    }
}

TEST_CASE("DaemonConfig: auto-export INI sections", "[daemon][config][auto-export]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    ScopedEnv env;
    env.unset("STATE_DIRECTORY");

    const QString ws = dir.filePath(QStringLiteral("ws"));
    const QString state = dir.filePath(QStringLiteral("state"));
    const QString runtime = dir.filePath(QStringLiteral("runtime"));
    const QString outHtml = dir.filePath(QStringLiteral("www-html"));
    const QString outMd = dir.filePath(QStringLiteral("www-md"));

    SECTION("parses multiple export sections sorted by id with defaults and format normalization") {
        const QString iniPath = writeIniFile(dir, QStringLiteral("export-ok.ini"), QStringLiteral(
            "[daemon]\n"
            "workspace=%1\n"
            "stateDir=%2\n"
            "runtimeDir=%3\n"
            "\n"
            "[export.site]\n"
            "notebook=Public Site\n"
            "directory=%4\n"
            "\n"
            "[export.docs]\n"
            "notebook=Docs\n"
            "directory=%5\n"
            "format=md\n"
            "includeAttachments=true\n"
            "debounceMs=100\n"
            "exportOnStart=false\n"
            "enabled=false\n")
            .arg(ws, state, runtime, outHtml, outMd));

        const auto res = parseDaemonConfig({QStringLiteral("--config"), iniPath});
        REQUIRE(res.ok);
        REQUIRE(res.config.autoExports.size() == 2);

        const auto& docs = res.config.autoExports.at(0);
        CHECK(docs.id == QStringLiteral("docs"));
        CHECK(docs.notebook == QStringLiteral("Docs"));
        CHECK(docs.directory == normalizeExportDirectory(outMd));
        CHECK(docs.format == QStringLiteral("markdown"));
        CHECK(docs.includeAttachments == true);
        CHECK(docs.debounceMs == 100);
        CHECK(docs.exportOnStart == false);
        CHECK(docs.enabled == false);
        CHECK(docs.source == AutoExportSource::Config);

        const auto& site = res.config.autoExports.at(1);
        CHECK(site.id == QStringLiteral("site"));
        CHECK(site.notebook == QStringLiteral("Public Site"));
        CHECK(site.directory == normalizeExportDirectory(outHtml));
        CHECK(site.format == QStringLiteral("html"));
        CHECK(site.includeAttachments == false);
        CHECK(site.debounceMs == kDefaultAutoExportDebounceMs);
        CHECK(site.exportOnStart == true);
        CHECK(site.enabled == true);
        CHECK(site.source == AutoExportSource::Config);
    }

    SECTION("normalizes htm format alias to html") {
        const QString iniPath = writeIniFile(dir, QStringLiteral("export-htm.ini"), QStringLiteral(
            "[daemon]\nworkspace=%1\n[export.web]\nnotebook=Web\ndirectory=%2\nformat=HTM\n")
            .arg(ws, outHtml));
        const auto res = parseDaemonConfig({QStringLiteral("--config"), iniPath});
        REQUIRE(res.ok);
        REQUIRE(res.config.autoExports.size() == 1);
        CHECK(res.config.autoExports.at(0).format == QStringLiteral("html"));
    }

    SECTION("rejects invalid export sections and keys") {
        const QString missingId = writeIniFile(dir, QStringLiteral("export-no-id.ini"), QStringLiteral(
            "[daemon]\nworkspace=%1\n[export]\nnotebook=A\ndirectory=%2\n").arg(ws, outHtml));
        CHECK_FALSE(parseDaemonConfig({QStringLiteral("--config"), missingId}).ok);

        const QString badId = writeIniFile(dir, QStringLiteral("export-bad-id.ini"), QStringLiteral(
            "[daemon]\nworkspace=%1\n[export.bad id]\nnotebook=A\ndirectory=%2\n").arg(ws, outHtml));
        CHECK_FALSE(parseDaemonConfig({QStringLiteral("--config"), badId}).ok);

        const QString unknownField = writeIniFile(dir, QStringLiteral("export-unknown.ini"), QStringLiteral(
            "[daemon]\nworkspace=%1\n[export.blog]\nnotebook=A\ndirectory=%2\nnonsense=1\n").arg(ws, outHtml));
        CHECK_FALSE(parseDaemonConfig({QStringLiteral("--config"), unknownField}).ok);

        const QString missingNb = writeIniFile(dir, QStringLiteral("export-no-nb.ini"), QStringLiteral(
            "[daemon]\nworkspace=%1\n[export.blog]\ndirectory=%2\n").arg(ws, outHtml));
        CHECK_FALSE(parseDaemonConfig({QStringLiteral("--config"), missingNb}).ok);

        const QString missingDir = writeIniFile(dir, QStringLiteral("export-no-dir.ini"), QStringLiteral(
            "[daemon]\nworkspace=%1\n[export.blog]\nnotebook=A\n").arg(ws));
        CHECK_FALSE(parseDaemonConfig({QStringLiteral("--config"), missingDir}).ok);

        const QString badFmt = writeIniFile(dir, QStringLiteral("export-bad-fmt.ini"), QStringLiteral(
            "[daemon]\nworkspace=%1\n[export.blog]\nnotebook=A\ndirectory=%2\nformat=pdf\n").arg(ws, outHtml));
        CHECK_FALSE(parseDaemonConfig({QStringLiteral("--config"), badFmt}).ok);

        const QString badDebounce = writeIniFile(dir, QStringLiteral("export-bad-db.ini"), QStringLiteral(
            "[daemon]\nworkspace=%1\n[export.blog]\nnotebook=A\ndirectory=%2\ndebounceMs=-1\n").arg(ws, outHtml));
        CHECK_FALSE(parseDaemonConfig({QStringLiteral("--config"), badDebounce}).ok);
    }

    SECTION("rejects duplicate target directories and unsafe daemon directories") {
        const QString dupDir = writeIniFile(dir, QStringLiteral("export-dup.ini"), QStringLiteral(
            "[daemon]\nworkspace=%1\n"
            "[export.a]\nnotebook=A\ndirectory=%2\n"
            "[export.b]\nnotebook=B\ndirectory=%2\n").arg(ws, outHtml));
        CHECK_FALSE(parseDaemonConfig({QStringLiteral("--config"), dupDir}).ok);

        const QString wsRoot = writeIniFile(dir, QStringLiteral("export-ws.ini"), QStringLiteral(
            "[daemon]\nworkspace=%1\n[export.a]\nnotebook=A\ndirectory=%1\n").arg(ws));
        CHECK_FALSE(parseDaemonConfig({QStringLiteral("--config"), wsRoot}).ok);

        const QString wsInternal = writeIniFile(dir, QStringLiteral("export-zinc.ini"), QStringLiteral(
            "[daemon]\nworkspace=%1\n[export.a]\nnotebook=A\ndirectory=%2\n")
            .arg(ws, QDir(ws).filePath(QStringLiteral(".zinc/out"))));
        CHECK_FALSE(parseDaemonConfig({QStringLiteral("--config"), wsInternal}).ok);

        const QString inState = writeIniFile(dir, QStringLiteral("export-state.ini"), QStringLiteral(
            "[daemon]\nworkspace=%1\nstateDir=%2\n[export.a]\nnotebook=A\ndirectory=%3\n")
            .arg(ws, state, QDir(state).filePath(QStringLiteral("site"))));
        CHECK_FALSE(parseDaemonConfig({QStringLiteral("--config"), inState}).ok);

        const QString inRuntime = writeIniFile(dir, QStringLiteral("export-rt.ini"), QStringLiteral(
            "[daemon]\nworkspace=%1\nruntimeDir=%2\n[export.a]\nnotebook=A\ndirectory=%3\n")
            .arg(ws, runtime, QDir(runtime).filePath(QStringLiteral("zinc-api/out"))));
        CHECK_FALSE(parseDaemonConfig({QStringLiteral("--config"), inRuntime}).ok);
    }
}

TEST_CASE("Daemon config: the shipped example configuration parses", "[daemon][config]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    QFile example(QStringLiteral(ZINC_DAEMON_EXAMPLE_INI));
    REQUIRE(example.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString original = QString::fromUtf8(example.readAll());

    const auto withTempPaths = [&](QString text) {
        text.replace(QStringLiteral("/srv/zinc/workspace"), dir.filePath(QStringLiteral("ws")));
        text.replace(QStringLiteral("/var/lib/zinc/default"), dir.filePath(QStringLiteral("state")));
        text.replace(QStringLiteral("/run/zinc/default"), dir.filePath(QStringLiteral("run")));
        text.replace(QStringLiteral("/srv/www/notes"), dir.filePath(QStringLiteral("www")));
        return text;
    };

    SECTION("as shipped") {
        const auto res = parseDaemonConfig({QStringLiteral("--config"),
            writeIniFile(dir, QStringLiteral("example.ini"), withTempPaths(original))});
        INFO(res.error.toStdString());
        REQUIRE(res.ok);
        CHECK(res.config.sync.incomingDirectShares == QStringLiteral("reject"));
        CHECK(res.config.shutdownTimeoutMs == 15000);
        CHECK(res.config.autoExports.isEmpty());
    }

    SECTION("with every commented-out key enabled") {
        // ';' lines are disabled keys and the sample export rule.
        static const QRegularExpression disabledKey(QStringLiteral("^;(\\[export\\.[a-z]+\\]|[A-Za-z]+=.*)$"));
        QStringList lines;
        for (const auto& raw : original.split(QLatin1Char('\n'))) {
            const auto m = disabledKey.match(raw);
            lines.append(m.hasMatch() ? m.captured(1) : raw);
        }
        const auto res = parseDaemonConfig({QStringLiteral("--config"),
            writeIniFile(dir, QStringLiteral("example-all.ini"), withTempPaths(lines.join(QLatin1Char('\n'))))});
        INFO(res.error.toStdString());
        REQUIRE(res.ok);
        CHECK(res.config.sync.userName == QStringLiteral("Team Server"));
        CHECK(res.config.sync.deviceName == QStringLiteral("zinc-server"));
        CHECK(res.config.sync.discoveryBackend == QStringLiteral("udp"));
        CHECK(res.config.autoExports.size() == 1);
    }
}
