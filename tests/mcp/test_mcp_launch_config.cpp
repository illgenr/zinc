#include <catch2/catch_test_macros.hpp>

#include "mcp/LaunchConfig.hpp"

#include <QProcess>
#include <QTemporaryDir>

using namespace zinc::mcp;

TEST_CASE("mcp launch: parses valid options and equals forms", "[mcp][launch]") {
    const auto a = parseLaunchArguments({"--zinc", "/opt/zinc/zinc", "--db", "/tmp/z.db", "--workspace", "ws-123"});
    REQUIRE(a.options.has_value());
    CHECK(a.options->zincPath == QStringLiteral("/opt/zinc/zinc"));
    CHECK(a.options->dbPath == QStringLiteral("/tmp/z.db"));
    CHECK(a.options->workspaceToken == QStringLiteral("ws-123"));
    CHECK_FALSE(a.options->readOnly);
    CHECK_FALSE(a.options->showHelp);
    CHECK_FALSE(a.options->showVersion);

    const auto ro = parseLaunchArguments({"--read-only", "--workspace", "ws-1"});
    REQUIRE(ro.options.has_value());
    CHECK(ro.options->readOnly);
    CHECK(ro.options->workspaceToken == QStringLiteral("ws-1"));

    const auto b = parseLaunchArguments({"--zinc=/opt/zinc", "--db=/tmp/a.db", "--workspace=tok"});
    REQUIRE(b.options.has_value());
    CHECK(b.options->zincPath == QStringLiteral("/opt/zinc"));
    CHECK(b.options->dbPath == QStringLiteral("/tmp/a.db"));
    CHECK(b.options->workspaceToken == QStringLiteral("tok"));

    const auto h = parseLaunchArguments({"--help"});
    REQUIRE(h.options.has_value());
    CHECK(h.options->showHelp);

    const auto v = parseLaunchArguments({"-v"});
    REQUIRE(v.options.has_value());
    CHECK(v.options->showVersion);
}

TEST_CASE("mcp launch: rejects unknown flags, positional args, and missing/empty values", "[mcp][launch]") {
    CHECK_FALSE(parseLaunchArguments({"--unknown"}).options.has_value());
    CHECK_FALSE(parseLaunchArguments({"positional"}).options.has_value());
    CHECK_FALSE(parseLaunchArguments({"--zinc"}).options.has_value());
    CHECK_FALSE(parseLaunchArguments({"--zinc", "   "}).options.has_value());
    CHECK_FALSE(parseLaunchArguments({"--db="}).options.has_value());
    CHECK_FALSE(parseLaunchArguments({"--workspace", ""}).options.has_value());
}

TEST_CASE("mcp launch: resolves explicit --zinc, sibling zinc, and macOS bundle candidates", "[mcp][launch]") {
    const auto fakeCheck = [](const QString& path) -> PathCheck {
        if (path == QLatin1String("/opt/bin/zinc") ||
            path == QLatin1String("/custom/rel/zinc") ||
            path == QLatin1String("/app/bin/zinc.app/Contents/MacOS/zinc")) {
            return PathCheck{true, false, true};
        }
        if (path == QLatin1String("/tmp/existing-dir")) {
            return PathCheck{true, true, true};
        }
        if (path == QLatin1String("/not-exec/zinc")) {
            return PathCheck{true, false, false};
        }
        return PathCheck{false, false, false};
    };

    SECTION("explicit relative --zinc resolved against workingDir") {
        LaunchOptions opts;
        opts.zincPath = QStringLiteral("rel/zinc");
        const auto res = resolveLaunchConfig(opts, QStringLiteral("/opt/bin/zinc-mcp"), QStringLiteral("/custom"),
                                             false, false, fakeCheck);
        REQUIRE(res.config.has_value());
        CHECK(res.config->zincExecutable == QStringLiteral("/custom/rel/zinc"));
    }

    SECTION("default sibling resolution") {
        LaunchOptions opts;
        const auto res = resolveLaunchConfig(opts, QStringLiteral("/opt/bin/zinc-mcp"), QStringLiteral("/work"),
                                             false, false, fakeCheck);
        REQUIRE(res.config.has_value());
        CHECK(res.config->zincExecutable == QStringLiteral("/opt/bin/zinc"));
    }

    SECTION("macOS app bundle fallback") {
        LaunchOptions opts;
        const auto res = resolveLaunchConfig(opts, QStringLiteral("/app/bin/zinc-mcp"), QStringLiteral("/work"),
                                             true, false, fakeCheck);
        REQUIRE(res.config.has_value());
        CHECK(res.config->zincExecutable == QStringLiteral("/app/bin/zinc.app/Contents/MacOS/zinc"));
    }

    SECTION("rejects non-executable zinc") {
        LaunchOptions opts;
        opts.zincPath = QStringLiteral("/not-exec/zinc");
        const auto res = resolveLaunchConfig(opts, QStringLiteral("/opt/bin/zinc-mcp"), QStringLiteral("/work"),
                                             false, false, fakeCheck);
        CHECK_FALSE(res.config.has_value());
    }

    SECTION("rejects directory for --db") {
        LaunchOptions opts;
        opts.dbPath = QStringLiteral("/tmp/existing-dir");
        const auto res = resolveLaunchConfig(opts, QStringLiteral("/opt/bin/zinc-mcp"), QStringLiteral("/work"),
                                             false, false, fakeCheck);
        CHECK_FALSE(res.config.has_value());
    }

    SECTION("rejects invalid workspace tokens") {
        LaunchOptions overlong;
        overlong.workspaceToken = QString(129, QLatin1Char('a'));
        CHECK_FALSE(resolveLaunchConfig(overlong, QStringLiteral("/opt/bin/zinc-mcp"), QStringLiteral("/work"),
                                        false, false, fakeCheck).config.has_value());

        LaunchOptions ctrl;
        ctrl.workspaceToken = QStringLiteral("ws\n1");
        CHECK_FALSE(resolveLaunchConfig(ctrl, QStringLiteral("/opt/bin/zinc-mcp"), QStringLiteral("/work"),
                                        false, false, fakeCheck).config.has_value());
    }
}

TEST_CASE("mcp launch: real zinc-mcp process exits 2 with empty stdout on invalid launch args", "[mcp][launch]") {
    QProcess proc;
    proc.start(QStringLiteral(ZINC_MCP_BINARY_PATH), {QStringLiteral("--zinc"), QStringLiteral("/nonexistent/zinc-bin")});
    REQUIRE(proc.waitForStarted(5000));
    proc.closeWriteChannel();
    REQUIRE(proc.waitForFinished(5000));
    CHECK(proc.exitCode() == 2);
    CHECK(proc.readAllStandardOutput().isEmpty());
    CHECK_FALSE(proc.readAllStandardError().isEmpty());
}
