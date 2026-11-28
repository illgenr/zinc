// The Gambit helper's library directory resolver (src/extensions/GambitDir.hpp).

#include "extensions/GambitDir.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

using namespace zinc::extensions;

namespace {
void makeDir(const QString& path) {
    REQUIRE(QDir().mkpath(path));
}
}  // namespace

TEST_CASE("the Gambit dir resolver prefers the environment, then the bundle, then the build tree",
          "[gambit][gambit-dir]") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString appDir = tmp.filePath("app");
    makeDir(appDir);

    GambitDirInputs in;
    in.appDir = appDir;
    in.buildDefault = QStringLiteral("/build/tree/install");

    SECTION("no bundle: the build tree default") {
        CHECK(resolveGambitDir(in) == QStringLiteral("/build/tree/install"));
    }
    SECTION("the build fallback can be switched off") {
        in.noBuildFallback = true;
        CHECK(resolveGambitDir(in).isEmpty());
    }
    SECTION("a gambit/ folder without lib/ is not a bundle") {
        makeDir(appDir + "/gambit");
        CHECK(resolveGambitDir(in) == QStringLiteral("/build/tree/install"));
    }
    SECTION("a bundled gambit/lib beside the executable wins over the build tree") {
        makeDir(appDir + "/gambit/lib");
        CHECK(resolveGambitDir(in) == QDir::cleanPath(appDir + "/gambit"));
        in.noBuildFallback = true;
        CHECK(resolveGambitDir(in) == QDir::cleanPath(appDir + "/gambit"));
    }
    SECTION("macOS looks in ../Resources/gambit") {
        const QString macos = tmp.filePath("zinc.app/Contents/MacOS");
        makeDir(macos);
        makeDir(tmp.filePath("zinc.app/Contents/Resources/gambit/lib"));
        in.appDir = macos;
        in.macBundleLayout = true;
        CHECK(resolveGambitDir(in)
              == QDir::cleanPath(tmp.filePath("zinc.app/Contents/Resources/gambit")));
        in.macBundleLayout = false;  // the Linux layout does not see it
        CHECK(resolveGambitDir(in) == QStringLiteral("/build/tree/install"));
    }
    SECTION("ZINC_GAMBIT_DIR beats everything, even when it does not exist") {
        makeDir(appDir + "/gambit/lib");
        in.envDir = QStringLiteral("/elsewhere/gambit");
        CHECK(resolveGambitDir(in) == QStringLiteral("/elsewhere/gambit"));
    }
}

TEST_CASE("the gsi resolver looks beside the library folder, then in the build tree", "[gambit][gambit-dir][gsi]") {
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const auto makeGsi = [&](const QString& dir) {
        REQUIRE(QDir().mkpath(dir + "/bin"));
        QFile f(dir + "/bin/gsi");
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write("#!/bin/sh\n");
        f.close();
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    };
    const QString bundled = tmp.filePath("app/gambit");
    const QString build = tmp.filePath("build/install");
#if defined(Q_OS_WIN)
    SKIP("the stand-in gsi is a POSIX file");
#endif
    CHECK(resolveGambitGsi(bundled, build, false).isEmpty());  // nothing there
    makeGsi(build);
    CHECK(resolveGambitGsi(bundled, build, false) == QFileInfo(build + "/bin/gsi").absoluteFilePath());
    CHECK(resolveGambitGsi(bundled, build, true).isEmpty());   // build fallback off
    CHECK(resolveGambitGsi("", build, false) == QFileInfo(build + "/bin/gsi").absoluteFilePath());
    makeGsi(bundled);
    CHECK(resolveGambitGsi(bundled, build, false) == QFileInfo(bundled + "/bin/gsi").absoluteFilePath());
    CHECK(resolveGambitGsi(bundled, build, true) == QFileInfo(bundled + "/bin/gsi").absoluteFilePath());
}
