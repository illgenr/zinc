#include "ui/AutoUpdater.hpp"
#include "ui/UpdateInstall.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace zinc::ui::update;

namespace {

bool touch(const QString& path) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly);
}

const QString kHashA = QStringLiteral("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
const QString kHashB = QStringLiteral("FEDCBA9876543210FEDCBA9876543210FEDCBA9876543210FEDCBA9876543210");

} // namespace

TEST_CASE("Update install mode round-trips and defaults to ask", "[updates]") {
    CHECK(parseInstallMode(installModeKey(InstallMode::Ask)) == InstallMode::Ask);
    CHECK(parseInstallMode(installModeKey(InstallMode::Automatic)) == InstallMode::Automatic);
    CHECK(parseInstallMode(installModeKey(InstallMode::Manual)) == InstallMode::Manual);
    CHECK(parseInstallMode(QString()) == InstallMode::Ask);
    CHECK(parseInstallMode(QStringLiteral("bogus")) == InstallMode::Ask);
    CHECK(installModeKey(InstallMode::Automatic) == QStringLiteral("automatic"));
}

TEST_CASE("Automatic update check asks once per version, installs when allowed", "[updates]") {
    // Nothing to do without an update, or when the user only checks by hand.
    CHECK(automaticAction(InstallMode::Ask, false, true, false) == AutomaticAction::None);
    CHECK(automaticAction(InstallMode::Manual, true, true, false) == AutomaticAction::None);

    // Ask: prompt for a new version, stay quiet after a No for that version.
    CHECK(automaticAction(InstallMode::Ask, true, true, false) == AutomaticAction::Prompt);
    CHECK(automaticAction(InstallMode::Ask, true, true, true) == AutomaticAction::None);

    // Automatic installs even a version declined earlier.
    CHECK(automaticAction(InstallMode::Automatic, true, true, false) == AutomaticAction::Install);
    CHECK(automaticAction(InstallMode::Automatic, true, true, true) == AutomaticAction::Install);

    // A copy that cannot replace itself falls back to the download-page notice.
    CHECK(automaticAction(InstallMode::Ask, true, false, false) == AutomaticAction::Notify);
    CHECK(automaticAction(InstallMode::Automatic, true, false, false) == AutomaticAction::Notify);
    CHECK(automaticAction(InstallMode::Automatic, true, false, true) == AutomaticAction::None);
}

TEST_CASE("Update checksum is read from SHA256SUMS by exact file name", "[updates]") {
    const QString sums = kHashA + QStringLiteral("  Zinc-2.2.0-x86_64.AppImage\n")
        + kHashB + QStringLiteral(" *Zinc-v2.2.0.exe\r\n")
        + QStringLiteral("not-a-hash  Zinc-2.2.0.dmg\n");

    CHECK(sha256ForFile(sums, QStringLiteral("Zinc-2.2.0-x86_64.AppImage")) == kHashA);
    CHECK(sha256ForFile(sums, QStringLiteral("Zinc-v2.2.0.exe")) == kHashB.toLower());
    CHECK(sha256ForFile(sums, QStringLiteral("Zinc-2.2.0.dmg")).isEmpty());
    CHECK(sha256ForFile(sums, QStringLiteral("Zinc-2.2.0")).isEmpty());
    CHECK(sha256ForFile(QString(), QStringLiteral("Zinc-v2.2.0.exe")).isEmpty());
}

TEST_CASE("Update target: Linux installs over the running AppImage only", "[updates]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString appImage = dir.filePath(QStringLiteral("Zinc-2.1.0-x86_64.AppImage"));
    REQUIRE(touch(appImage));

    const auto target = detectInstallTarget(QStringLiteral("linux"), QStringLiteral("/tmp/.mount_x/usr/bin/zinc"), appImage);
    CHECK(target.kind == InstallKind::AppImage);
    CHECK(target.targetPath == appImage);

    // A plain build or distro package (no $APPIMAGE) opens the download page instead.
    CHECK(detectInstallTarget(QStringLiteral("linux"), QStringLiteral("/usr/bin/zinc"), QString()).kind == InstallKind::None);
    CHECK(detectInstallTarget(QStringLiteral("linux"), QString(), dir.filePath(QStringLiteral("missing.AppImage"))).kind
          == InstallKind::None);
}

TEST_CASE("Update target: Windows needs the installer's maintenance tool", "[updates]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString exe = dir.filePath(QStringLiteral("Zinc/zinc.exe"));
    REQUIRE(touch(exe));

    // Portable zip: no maintenancetool.exe beside zinc.exe.
    CHECK(detectInstallTarget(QStringLiteral("windows"), exe, QString()).kind == InstallKind::None);

    REQUIRE(touch(dir.filePath(QStringLiteral("Zinc/maintenancetool.exe"))));
    const auto target = detectInstallTarget(QStringLiteral("windows"), exe, QString());
    CHECK(target.kind == InstallKind::WindowsInstaller);
    CHECK(target.targetPath == exe);
    CHECK_FALSE(target.needsElevation);
}

TEST_CASE("Update target: macOS replaces the enclosing app bundle", "[updates]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString exe = dir.filePath(QStringLiteral("Applications/zinc.app/Contents/MacOS/zinc"));
    REQUIRE(touch(exe));

    const auto target = detectInstallTarget(QStringLiteral("macos"), exe, QString());
    CHECK(target.kind == InstallKind::MacBundle);
    CHECK(target.targetPath == dir.filePath(QStringLiteral("Applications/zinc.app")));

    // A bare binary outside a bundle (a dev build) is not replaced.
    const QString bare = dir.filePath(QStringLiteral("build/bin/zinc"));
    REQUIRE(touch(bare));
    CHECK(detectInstallTarget(QStringLiteral("macos"), bare, QString()).kind == InstallKind::None);

    CHECK(detectInstallTarget(QStringLiteral("ios"), exe, QString()).kind == InstallKind::None);
}

TEST_CASE("Update helper command passes the package, target and restart choice", "[updates]") {
    const InstallTarget appImage{InstallKind::AppImage, QStringLiteral("/home/u/Apps/Zinc.AppImage"), false};
    const auto appImageCommand = applyHelperCommand(appImage, QStringLiteral("/c/apply_update.sh"),
                                         QStringLiteral("/c/Zinc-2.2.0-x86_64.AppImage"), 4242, true,
                                         QStringLiteral("/c/update.log"));
    // The AppImage's variables are dropped by env(1), after the exec has left the image:
    // appimage-builder's exec hook crashes the forked child when they are removed in-process.
    CHECK(appImageCommand.program == QStringLiteral("/usr/bin/env"));
    QStringList expectedAppImageArgs;
    const auto removed = appImageEnvironmentToRemove();
    for (const auto& name : removed) {
        expectedAppImageArgs << QStringLiteral("-u") << name;
    }
    expectedAppImageArgs << QStringLiteral("/bin/sh") << QStringLiteral("/c/apply_update.sh")
                         << QStringLiteral("4242") << QStringLiteral("appimage")
                         << QStringLiteral("/c/Zinc-2.2.0-x86_64.AppImage")
                         << QStringLiteral("/home/u/Apps/Zinc.AppImage") << QStringLiteral("1")
                         << QStringLiteral("/c/update.log");
    CHECK(appImageCommand.arguments == expectedAppImageArgs);

    const InstallTarget mac{InstallKind::MacBundle, QStringLiteral("/Applications/zinc.app"), false};
    const auto macCommand = applyHelperCommand(mac, QStringLiteral("/c/apply_update.sh"),
                                               QStringLiteral("/c/Zinc-2.2.0.dmg"), 7, false, QStringLiteral("/c/l"));
    CHECK(macCommand.program == QStringLiteral("/bin/sh"));
    CHECK(macCommand.arguments.at(2) == QStringLiteral("macos"));
    CHECK(macCommand.arguments.at(5) == QStringLiteral("0"));

    const InstallTarget win{InstallKind::WindowsInstaller, QStringLiteral("C:/Program Files/Zinc/zinc.exe"), true};
    const auto winCommand = applyHelperCommand(win, QStringLiteral("C:/c/apply_update.ps1"),
                                               QStringLiteral("C:/c/Zinc-v2.2.0.exe"), 99, true, QStringLiteral("C:/c/l"));
    CHECK(winCommand.program == QStringLiteral("powershell.exe"));
    const auto& args = winCommand.arguments;
    const auto valueOf = [&args](const QString& name) {
        const auto index = args.indexOf(name);
        return index >= 0 && index + 1 < args.size() ? args.at(index + 1) : QString();
    };
    CHECK(valueOf(QStringLiteral("-ProcessId")) == QStringLiteral("99"));
    CHECK(valueOf(QStringLiteral("-Relaunch")) == QStringLiteral("1"));
    CHECK(valueOf(QStringLiteral("-Elevate")) == QStringLiteral("1"));
    CHECK(QDir::fromNativeSeparators(valueOf(QStringLiteral("-AppPath"))) == QStringLiteral("C:/Program Files/Zinc/zinc.exe"));

    CHECK(applyHelperCommand({}, QStringLiteral("s"), QStringLiteral("p"), 1, true, QStringLiteral("l")).program.isEmpty());
}

TEST_CASE("Update helper scripts are embedded for every install kind", "[updates]") {
    CHECK(QFile::exists(helperScriptResource(InstallKind::AppImage)));
    CHECK(QFile::exists(helperScriptResource(InstallKind::MacBundle)));
    CHECK(QFile::exists(helperScriptResource(InstallKind::WindowsInstaller)));
    CHECK(helperScriptResource(InstallKind::None).isEmpty());
    CHECK(appImageEnvironmentToRemove().contains(QStringLiteral("APPIMAGE")));
    CHECK(appImageEnvironmentToRemove().contains(QStringLiteral("LD_LIBRARY_PATH")));
}

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
namespace {

// A fake release served from file:// URLs: a download page, the new AppImage and SHA256SUMS.
struct FakeRelease {
    QTemporaryDir dir;
    QString appImage;
    QByteArray package = QByteArrayLiteral("#!/bin/sh\necho new zinc\n");

    explicit FakeRelease(bool correctChecksum) {
        REQUIRE(dir.isValid());
        appImage = dir.filePath(QStringLiteral("Applications/Zinc.AppImage"));
        REQUIRE(touch(appImage));
        const QString release = dir.filePath(QStringLiteral("release/v99.0.0"));
        QDir().mkpath(release);
        write(release + QStringLiteral("/Zinc-99.0.0-x86_64.AppImage"), package);
        const QByteArray hash = correctChecksum
            ? QCryptographicHash::hash(package, QCryptographicHash::Sha256).toHex()
            : QByteArray(64, 'a');
        write(release + QStringLiteral("/SHA256SUMS"), hash + "  Zinc-99.0.0-x86_64.AppImage\n");
        const QString href = QUrl::fromLocalFile(release + QStringLiteral("/Zinc-99.0.0-x86_64.AppImage")).toString();
        write(dir.filePath(QStringLiteral("download.html")),
              QStringLiteral("<a href=\"%1\">Linux</a>").arg(href).toUtf8());
    }

    static void write(const QString& path, const QByteArray& data) {
        QFile file(path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write(data);
    }

    QString pageUrl() const {
        return QUrl::fromLocalFile(dir.filePath(QStringLiteral("download.html"))).toString();
    }
};

// Points the updater at the fake release and isolates its settings and cache.
struct UpdaterEnvironment {
    explicit UpdaterEnvironment(const FakeRelease& release) {
        QStandardPaths::setTestModeEnabled(true);
        qputenv("APPIMAGE", release.appImage.toUtf8());
        qputenv("ZINC_UPDATE_PAGE_URL", release.pageUrl().toUtf8());
        clearSettings();
    }
    ~UpdaterEnvironment() {
        clearSettings();
        QDir(QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath(QStringLiteral("updates")))
            .removeRecursively();
        qunsetenv("APPIMAGE");
        qunsetenv("ZINC_UPDATE_PAGE_URL");
        QStandardPaths::setTestModeEnabled(false);
    }
    static void clearSettings() {
        QSettings settings;
        settings.remove(QStringLiteral("updates/install_mode"));
        settings.remove(QStringLiteral("updates/ignored_version"));
    }
};

} // namespace

TEST_CASE("AutoUpdater downloads and verifies an AppImage update in automatic mode", "[updates]") {
    FakeRelease release(true);
    UpdaterEnvironment environment(release);
    zinc::ui::AutoUpdater updater;
    REQUIRE(updater.canInstall());
    updater.setInstallMode(QStringLiteral("automatic"));
    REQUIRE(updater.installMode() == QStringLiteral("automatic"));

    QSignalSpy downloaded(&updater, &zinc::ui::AutoUpdater::updateDownloaded);
    QSignalSpy prompt(&updater, &zinc::ui::AutoUpdater::autoUpdatePromptRequested);
    updater.checkForUpdates(false);
    QTRY_COMPARE(downloaded.count(), 1);
    CHECK(prompt.isEmpty());
    CHECK(updater.latestVersion() == QStringLiteral("99.0.0"));
    CHECK(updater.readyToInstall());
    CHECK_FALSE(updater.downloading());

    const QString cached = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
        .filePath(QStringLiteral("updates/Zinc-99.0.0-x86_64.AppImage"));
    QFile file(cached);
    REQUIRE(file.open(QIODevice::ReadOnly));
    CHECK(file.readAll() == release.package);
    CHECK_FALSE(QFile::exists(cached + QStringLiteral(".part")));

    QSignalSpy restart(&updater, &zinc::ui::AutoUpdater::restartRequested);
    updater.restartNow();
    CHECK(restart.count() == 1);
}

TEST_CASE("AutoUpdater discards an update whose checksum does not match", "[updates]") {
    FakeRelease release(false);
    UpdaterEnvironment environment(release);
    zinc::ui::AutoUpdater updater;

    QSignalSpy completed(&updater, &zinc::ui::AutoUpdater::updateCheckCompleted);
    QSignalSpy ready(&updater, &zinc::ui::AutoUpdater::updateReady);
    updater.checkForUpdates(true);
    QTRY_COMPARE(completed.count(), 1);
    REQUIRE(ready.count() == 1);

    QSignalSpy failed(&updater, &zinc::ui::AutoUpdater::updateInstallFailed);
    QSignalSpy downloaded(&updater, &zinc::ui::AutoUpdater::updateDownloaded);
    updater.downloadAndInstall();
    QTRY_COMPARE(failed.count(), 1);
    CHECK(downloaded.isEmpty());
    CHECK_FALSE(updater.readyToInstall());
    CHECK(failed.first().first().toString().contains(QStringLiteral("checksum")));
    const QDir updates(QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath(QStringLiteral("updates")));
    CHECK(updates.entryList(QDir::Files).isEmpty());
}

TEST_CASE("AutoUpdater asks once per version and remembers don't ask again", "[updates]") {
    FakeRelease release(true);
    UpdaterEnvironment environment(release);
    zinc::ui::AutoUpdater updater;
    REQUIRE(updater.installMode() == QStringLiteral("ask"));

    QSignalSpy prompt(&updater, &zinc::ui::AutoUpdater::autoUpdatePromptRequested);
    QSignalSpy completed(&updater, &zinc::ui::AutoUpdater::updateCheckCompleted);
    updater.checkForUpdates(false);
    QTRY_COMPARE(prompt.count(), 1);

    SECTION("No skips this version but asks for the next one") {
        updater.answerAutoUpdatePrompt(false, false);
        CHECK(updater.installMode() == QStringLiteral("ask"));
        updater.checkForUpdates(false);
        QTRY_COMPARE(completed.count(), 2);
        CHECK(prompt.count() == 1);
    }

    SECTION("No with don't ask again stops automatic checks") {
        updater.answerAutoUpdatePrompt(false, true);
        CHECK(updater.installMode() == QStringLiteral("manual"));
        updater.checkForUpdates(false);
        QTest::qWait(50);
        CHECK(completed.count() == 1);
    }

    SECTION("Yes with don't ask again installs now and from then on") {
        QSignalSpy downloaded(&updater, &zinc::ui::AutoUpdater::updateDownloaded);
        updater.answerAutoUpdatePrompt(true, true);
        CHECK(updater.installMode() == QStringLiteral("automatic"));
        QTRY_COMPARE(downloaded.count(), 1);
    }
}
#endif
