// REPL provider registry (plan/language-providers.md, milestone 1): pure lookups, the exact
// legacy fences, the session factory's spec and availability.

#include "extensions/ReplProviders.hpp"

#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

using namespace zinc::extensions;

TEST_CASE("built-in providers keep the exact legacy fences", "[repl-providers]") {
    const auto& all = builtinReplProviders();
    REQUIRE(all.size() == 2);
    CHECK(all[0].id == "biwa");
    CHECK(all[0].fence == "zinc-repl");
    CHECK(all[1].id == "gambit");
    CHECK(all[1].fence == "zinc-repl-gambit");
    CHECK(all[0].fence == replLanguageFor(SchemeRuntimeKind::Biwa));
    CHECK(all[1].fence == replLanguageFor(SchemeRuntimeKind::Gambit));
    CHECK(all[0].badge.isEmpty());
    CHECK(all[1].badge == "Gambit");
}

TEST_CASE("lookup by fence and by id", "[repl-providers]") {
    const auto& all = builtinReplProviders();
    CHECK(findReplProviderByFence(all, "zinc-repl")->id == "biwa");
    CHECK(findReplProviderByFence(all, "zinc-repl-gambit")->id == "gambit");
    CHECK(findReplProviderById(all, "gambit")->fence == "zinc-repl-gambit");
    CHECK_FALSE(findReplProviderByFence(all, "").has_value());
    CHECK_FALSE(findReplProviderByFence(all, "scheme").has_value());
    CHECK_FALSE(findReplProviderByFence(all, "ZINC-REPL").has_value());
    CHECK_FALSE(findReplProviderByFence(all, "zinc-repl:org.example.python/python").has_value());
    CHECK_FALSE(findReplProviderById(all, "zinc-repl").has_value());
    CHECK_FALSE(findReplProviderByFence({}, "zinc-repl").has_value());
}

TEST_CASE("an unknown fence runs on the first provider", "[repl-providers]") {
    const auto& all = builtinReplProviders();
    CHECK(replProviderOrDefault(all, "python").id == "biwa");
    CHECK(replProviderOrDefault(all, "zinc-repl-gambit").id == "gambit");
    CHECK(replProviderOrDefault({}, "x").id == "biwa");
}

TEST_CASE("the session factory picks helper, init file and timeout per provider",
          "[repl-providers]") {
    ReplHostSettings host;
    host.biwaHelper = "/h/biwa";
    host.gambitHelper = "/h/gambit";
    host.gambitInitPath = "/c/init.scm";
    host.biwaTimeoutMs = 10000;
    host.gambitTimeoutMs = 0;
    const auto& all = builtinReplProviders();

    const ReplSessionSpec biwa = makeReplSessionSpec(all[0], host);
    CHECK(biwa.helperProgram == "/h/biwa");
    CHECK(biwa.initPath.isEmpty());
    CHECK(biwa.timeoutMs == 10000);

    const ReplSessionSpec gambit = makeReplSessionSpec(all[1], host);
    CHECK(gambit.helperProgram == "/h/gambit");
    CHECK(gambit.initPath == "/c/init.scm");
    CHECK(gambit.timeoutMs == 0);

    host.gambitTimeoutMs = 7000;
    CHECK(makeReplSessionSpec(all[1], host).timeoutMs == 7000);
    CHECK(makeReplSessionSpec(all[0], host).timeoutMs == 10000);
}

TEST_CASE("availability follows the provider's own helper", "[repl-providers]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    #if defined(Q_OS_WIN)
    const QString exe = dir.filePath("helper.exe");  // Windows only calls a file executable by its suffix
#else
    const QString exe = dir.filePath("helper");
#endif
    QFile f(exe);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("#!/bin/sh\n");
    f.setPermissions(f.permissions() | QFileDevice::ExeOwner);
    f.close();

    ReplHostSettings host;
    host.biwaHelper = exe;
    host.gambitHelper = dir.filePath("missing");
    const auto& all = builtinReplProviders();
    CHECK(isProviderAvailable(all[0], host));
    CHECK_FALSE(isProviderAvailable(all[1], host));
    host.gambitHelper = exe;
    host.biwaHelper = dir.filePath("missing");
    CHECK_FALSE(isProviderAvailable(all[0], host));
    CHECK(isProviderAvailable(all[1], host));
}
