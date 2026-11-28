// Installing a package from a folder and the trust records bound to it (plan/language-providers.md,
// milestone 3): staging, validation, atomic switch, failure and crash recovery, content hash,
// trust key. Pure filesystem tests; nothing is executed.

#include "extensions/ExtensionScan.hpp"
#include "extensions/PackageInstall.hpp"
#include "extensions/PackageTrust.hpp"
#include "extensions/ReplProviders.hpp"
#include "fixtures.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <algorithm>

#include <catch2/catch_test_macros.hpp>

#if defined(Q_OS_UNIX)
#include <sys/stat.h>
#endif

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

void writeFile(const QString& path, const QByteArray& content) {
    REQUIRE(QDir().mkpath(QFileInfo(path).absolutePath()));
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(content);
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

// A copy of the reference Python package under `root/<folder>`.
QString copyPythonPackage(const QString& root, const QString& folder = QStringLiteral("src")) {
    const QString target = QDir(root).filePath(folder);
    REQUIRE(QDir().mkpath(target));
    for (const char* name : {"manifest.json", "adapter.py"}) {
        REQUIRE(QFile::copy(fixturePath(QStringLiteral("packages/python-repl/") + name),
                            target + QLatin1Char('/') + name));
    }
    return target;
}

const FindOnPath kHasPython = [](const QString& program) {
    return program == QLatin1String("python3") ? QStringLiteral("/usr/bin/python3") : QString();
};
const FindOnPath kNothing = [](const QString&) { return QString(); };

QStringList hiddenEntries(const QString& dir) {
    QStringList names = QDir(dir).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot);
    names.erase(std::remove_if(names.begin(), names.end(), [](const QString& n) { return !n.startsWith('.'); }),
                names.end());
    return names;
}

QString platform() { return QStringLiteral("linux"); }

zinc::Result<StagedPackage, PackageError> stage(const QString& source, const QString& dir,
                                          const FindOnPath& find = kHasPython) {
    return stagePackage(source, dir, platform(), find);
}

}  // namespace

// ---- content hash and trust key ------------------------------------------------------------

TEST_CASE("the content hash changes with any file change and ignores caches", "[trust]") {
    QTemporaryDir root;
    const QString pkg = copyPythonPackage(root.path());
    const auto base = packageContentHash(pkg);
    REQUIRE(base.is_ok());
    CHECK(base.unwrap().size() == 64);
    CHECK(packageContentHash(pkg).unwrap() == base.unwrap());  // stable

    SECTION("edited content") {
        writeFile(pkg + "/adapter.py", readFile(pkg + "/adapter.py") + "\n#");
        CHECK(packageContentHash(pkg).unwrap() != base.unwrap());
    }
    SECTION("an added file, even an empty one") {
        writeFile(pkg + "/extra.txt", "");
        CHECK(packageContentHash(pkg).unwrap() != base.unwrap());
    }
    SECTION("a removed file") {
        REQUIRE(QFile::remove(pkg + "/adapter.py"));
        CHECK(packageContentHash(pkg).unwrap() != base.unwrap());
    }
    SECTION("a renamed file") {
        REQUIRE(QFile::rename(pkg + "/adapter.py", pkg + "/adapter2.py"));
        CHECK(packageContentHash(pkg).unwrap() != base.unwrap());
    }
    SECTION("a subfolder") {
        REQUIRE(QDir().mkpath(pkg + "/lib"));
        CHECK(packageContentHash(pkg).unwrap() != base.unwrap());
    }
#if defined(Q_OS_UNIX)
    SECTION("the executable bit") {
        REQUIRE(QFile::setPermissions(pkg + "/adapter.py", QFile::permissions(pkg + "/adapter.py") | QFile::ExeOwner));
        CHECK(packageContentHash(pkg).unwrap() != base.unwrap());
    }
    SECTION("a link is hashed as a link, never followed") {
        REQUIRE(QFile::link(pkg + "/adapter.py", pkg + "/alias"));
        const auto linked = packageContentHash(pkg);
        REQUIRE(linked.is_ok());
        CHECK(linked.unwrap() != base.unwrap());
    }
#endif
    SECTION("a bytecode cache the interpreter wrote is ignored") {
        writeFile(pkg + "/__pycache__/adapter.cpython-312.pyc", "bytecode");
        CHECK(packageContentHash(pkg).unwrap() == base.unwrap());
    }
}

TEST_CASE("the content hash is bounded", "[trust]") {
    QTemporaryDir root;
    const QString pkg = QDir(root.path()).filePath("big");
    SECTION("too many files") {
        for (int i = 0; i <= package_limits::kMaxFiles; ++i) writeFile(pkg + QStringLiteral("/f%1").arg(i), "");
        const auto hash = packageContentHash(pkg);
        REQUIRE(hash.is_err());
        CHECK(hash.unwrap_err().code == "too-many-files");
    }
    SECTION("a file over the limit") {
        writeFile(pkg + "/big.bin", QByteArray(package_limits::kMaxFileBytes + 1, 'x'));
        CHECK(packageContentHash(pkg).unwrap_err().code == "file-too-large");
    }
    SECTION("not a folder") {
        CHECK(packageContentHash(root.path() + "/missing").unwrap_err().code == "not-a-folder");
    }
}

TEST_CASE("the trust key binds package, content and launch", "[trust]") {
    const LaunchIdentity launch{"python", "python3", {"-u", "adapter.py"}, "/usr/bin/python3"};
    const QString key = trustKey("org.example.py", "abc", launch);
    CHECK(key.size() == 64);
    CHECK(trustKey("org.example.py", "abc", launch) == key);

    CHECK(trustKey("org.example.other", "abc", launch) != key);
    CHECK(trustKey("org.example.py", "abd", launch) != key);
    auto changed = launch;
    changed.providerId = "python2";
    CHECK(trustKey("org.example.py", "abc", changed) != key);
    changed = launch;
    changed.interpreter = "/opt/python/bin/python3";  // the chosen interpreter changed
    CHECK(trustKey("org.example.py", "abc", changed) != key);
    changed = launch;
    changed.args = {"-u", "other.py"};
    CHECK(trustKey("org.example.py", "abc", changed) != key);
    changed = launch;
    changed.command = "python";
    CHECK(trustKey("org.example.py", "abc", changed) != key);
    // Field boundaries cannot be shifted to collide.
    CHECK(trustKey("a", "bc", launch) != trustKey("ab", "c", launch));
}

TEST_CASE("trust state from the recorded and the current key", "[trust]") {
    CHECK(evaluateTrust("", "k") == TrustState::Untrusted);
    CHECK(evaluateTrust("", "") == TrustState::Untrusted);
    CHECK(evaluateTrust("k", "k") == TrustState::Trusted);
    CHECK(evaluateTrust("k", "other") == TrustState::Changed);
    CHECK(evaluateTrust("k", "") == TrustState::Changed);
}

TEST_CASE("trust records and interpreter choices persist per package and provider", "[trust]") {
    QTemporaryDir root;
    const QString dir = root.path();
    CHECK(readTrustRecord(dir, "org.example.py", "python").isEmpty());
    writeTrustRecord(dir, "org.example.py", "python", "key1");
    writeTrustRecord(dir, "org.example.py", "other", "key2");
    writeTrustRecord(dir, "org.example.second", "python", "key3");
    CHECK(readTrustRecord(dir, "org.example.py", "python") == "key1");
    CHECK(readTrustRecord(dir, "org.example.py", "other") == "key2");
    CHECK(readTrustRecord(dir, "org.example.second", "python") == "key3");

    writeInterpreter(dir, "org.example.py", "python", "/opt/py/bin/python3");
    CHECK(readInterpreter(dir, "org.example.py", "python") == "/opt/py/bin/python3");
    writeInterpreter(dir, "org.example.py", "python", "");
    CHECK(readInterpreter(dir, "org.example.py", "python").isEmpty());
    writeInterpreter(dir, "org.example.py", "python", "/opt/py/bin/python3");

    clearTrustRecords(dir, "org.example.second");
    CHECK(readTrustRecord(dir, "org.example.second", "python").isEmpty());
    writeTrustRecord(dir, "org.example.second", "python", "key3");
    writeInterpreter(dir, "org.example.second", "python", "/keep/me");
    clearTrustRecords(dir, "org.example.second");
    CHECK(readInterpreter(dir, "org.example.second", "python") == "/keep/me");  // an update keeps the choice
    writeTrustRecord(dir, "org.example.second", "python", "key3");
    writeInterpreter(dir, "org.example.second", "python", "");

    // The disabled list shares the file and is left alone.
    QSettings(trustSettingsPath(dir), QSettings::IniFormat).setValue("extensions/disabled", QStringList{"x"});
    clearPackageRecords(dir, "org.example.py");
    CHECK(readTrustRecord(dir, "org.example.py", "python").isEmpty());
    CHECK(readTrustRecord(dir, "org.example.py", "other").isEmpty());
    CHECK(readInterpreter(dir, "org.example.py", "python").isEmpty());
    CHECK(readTrustRecord(dir, "org.example.second", "python") == "key3");
    CHECK(QSettings(trustSettingsPath(dir), QSettings::IniFormat).value("extensions/disabled").toStringList()
          == QStringList{"x"});
}

TEST_CASE("an interpreter must be an executable file", "[trust]") {
    QTemporaryDir root;
    writeFile(root.path() + "/plain", "x");
    CHECK_FALSE(isUsableInterpreter(""));
    CHECK_FALSE(isUsableInterpreter(root.path() + "/missing"));
    CHECK_FALSE(isUsableInterpreter(root.path()));
#if defined(Q_OS_UNIX)
    CHECK_FALSE(isUsableInterpreter(root.path() + "/plain"));
    REQUIRE(QFile::setPermissions(root.path() + "/plain", QFile::permissions(root.path() + "/plain") | QFile::ExeOwner));
    CHECK(isUsableInterpreter(root.path() + "/plain"));
#endif
}

// ---- staging --------------------------------------------------------------------------------

TEST_CASE("staging copies, validates and previews without touching the live packages", "[install]") {
    QTemporaryDir root;
    const QString source = copyPythonPackage(root.path());
    const QString dir = QDir(root.path()).filePath("extensions");

    const auto staged = stage(source, dir);
    REQUIRE(staged.is_ok());
    const StagedPackage& s = staged.unwrap();
    CHECK(s.manifest.id == "org.example.python-repl");
    CHECK(QFileInfo(s.stagingPath).fileName().startsWith(".staging-"));
    CHECK(s.targetPath == QDir(dir).filePath("org.example.python-repl"));
    CHECK_FALSE(QFileInfo::exists(s.targetPath));
    CHECK(s.replacedFolders.isEmpty());
    CHECK(s.contentHash == packageContentHash(s.stagingPath).unwrap());
    CHECK(s.contentHash == packageContentHash(source).unwrap());  // same files
    CHECK(QFileInfo::exists(s.stagingPath + "/adapter.py"));
    CHECK(QFileInfo::exists(source + "/adapter.py"));  // the source is untouched
    // Hidden from the scan.
    CHECK(scanExtensionsDirectory(dir).isEmpty());

    REQUIRE(s.preview.providers.size() == 1);
    const ProviderPreview& p = s.preview.providers[0];
    CHECK(p.providerId == "python");
    CHECK(p.label == "Python");
    CHECK(p.command == "python3");
    CHECK(p.args == QStringList{"-u", "adapter.py"});
    CHECK(p.hasEntry);
    CHECK(p.needsInterpreter);
    CHECK(p.interpreterFound == "/usr/bin/python3");
    CHECK(s.preview.name == "Python REPL");
    CHECK(s.preview.version == "0.1.0");

    discardStaged(s);
    CHECK(hiddenEntries(dir).isEmpty());
}

TEST_CASE("the preview says when the interpreter is missing", "[install]") {
    QTemporaryDir root;
    const QString source = copyPythonPackage(root.path());
    const auto staged = stage(source, QDir(root.path()).filePath("extensions"), kNothing);
    REQUIRE(staged.is_ok());  // installable; Run explains and Settings lets the user choose one
    CHECK(staged.unwrap().preview.providers[0].needsInterpreter);
    CHECK(staged.unwrap().preview.providers[0].interpreterFound.isEmpty());
    discardStaged(staged.unwrap());
}

TEST_CASE("staging rejects a package that is not usable here, leaving no staging folder", "[install]") {
    QTemporaryDir root;
    const QString dir = QDir(root.path()).filePath("extensions");
    QDir().mkpath(dir);
    const auto rejected = [&](const QString& source, const QString& code) {
        const auto result = stage(source, dir);
        REQUIRE(result.is_err());
        CHECK(result.unwrap_err().code == code);
        CHECK(hiddenEntries(dir).isEmpty());
        CHECK(scanExtensionsDirectory(dir).isEmpty());
    };

    SECTION("not a folder") {
        writeFile(root.path() + "/file.txt", "x");
        rejected(root.path() + "/file.txt", "not-a-folder");
        rejected(root.path() + "/missing", "not-a-folder");
    }
    SECTION("no manifest") {
        QDir().mkpath(root.path() + "/empty");
        rejected(root.path() + "/empty", "invalid-package");
    }
    SECTION("a broken manifest") {
        const QString src = copyPythonPackage(root.path());
        writeFile(src + "/manifest.json", "{ nope");
        rejected(src, "invalid-package");
    }
    SECTION("a file the launch names is missing") {
        const QString src = copyPythonPackage(root.path());
        REQUIRE(QFile::remove(src + "/adapter.py"));
        const auto result = stage(src, dir);
        REQUIRE(result.is_err());
        CHECK(result.unwrap_err().code == "invalid-package");
        CHECK(result.unwrap_err().path == "adapter.py");
        CHECK(hiddenEntries(dir).isEmpty());
    }
    SECTION("no launch for this platform and no commands") {
        const QString src = copyPythonPackage(root.path());
        const auto result = stagePackage(src, dir, "freebsd", kHasPython);
        REQUIRE(result.is_err());
        CHECK(result.unwrap_err().code == "no-platform-entry");
        CHECK(hiddenEntries(dir).isEmpty());
    }
    SECTION("a file over the size limit") {
        const QString src = copyPythonPackage(root.path());
        writeFile(src + "/big.bin", QByteArray(package_limits::kMaxFileBytes + 1, 'x'));
        rejected(src, "file-too-large");
    }
    SECTION("too many files") {
        const QString src = copyPythonPackage(root.path());
        for (int i = 0; i <= package_limits::kMaxFiles; ++i) writeFile(src + QStringLiteral("/d/f%1").arg(i), "");
        rejected(src, "too-many-files");
    }
#if defined(Q_OS_UNIX)
    SECTION("a symlink") {
        const QString src = copyPythonPackage(root.path());
        REQUIRE(QFile::link("/etc/passwd", src + "/passwd"));
        const auto result = stage(src, dir);
        REQUIRE(result.is_err());
        CHECK(result.unwrap_err().code == "symlink");
        CHECK(result.unwrap_err().path == "passwd");
        CHECK(hiddenEntries(dir).isEmpty());
    }
    SECTION("a link to a folder") {
        const QString src = copyPythonPackage(root.path());
        REQUIRE(QFile::link("/etc", src + "/etc"));
        rejected(src, "symlink");
    }
    SECTION("a named pipe") {
        const QString src = copyPythonPackage(root.path());
        REQUIRE(::mkfifo((src + "/pipe").toLocal8Bit().constData(), 0600) == 0);
        rejected(src, "special-file");
    }
#endif
}

// ---- activation -----------------------------------------------------------------------------

TEST_CASE("activating a staged package makes it the live one", "[install]") {
    QTemporaryDir root;
    const QString dir = QDir(root.path()).filePath("extensions");
    const auto staged = stage(copyPythonPackage(root.path()), dir);
    REQUIRE(staged.is_ok());
    const auto live = activateStaged(staged.unwrap());
    REQUIRE(live.is_ok());
    CHECK(live.unwrap() == QDir(dir).filePath("org.example.python-repl"));
    CHECK(hiddenEntries(dir).isEmpty());
    const auto scanned = scanExtensionsDirectory(dir);
    REQUIRE(scanned.size() == 1);
    CHECK(scanned[0].valid());
    CHECK(scanned[0].folderName == "org.example.python-repl");
    CHECK(packageContentHash(live.unwrap()).unwrap() == staged.unwrap().contentHash);
}

TEST_CASE("installing over an existing version replaces it atomically", "[install]") {
    QTemporaryDir root;
    const QString dir = QDir(root.path()).filePath("extensions");
    const QString v1 = copyPythonPackage(root.path(), "v1");
    REQUIRE(activateStaged(stage(v1, dir).unwrap()).is_ok());

    const QString v2 = copyPythonPackage(root.path(), "v2");
    writeFile(v2 + "/adapter.py", readFile(v2 + "/adapter.py") + "\n# v2\n");
    writeFile(v2 + "/NEW.txt", "new");
    const auto staged = stage(v2, dir);
    REQUIRE(staged.is_ok());
    CHECK(staged.unwrap().replacedFolders == QStringList{QDir(dir).filePath("org.example.python-repl")});
    CHECK(staged.unwrap().replacedVersion == "0.1.0");
    REQUIRE(activateStaged(staged.unwrap()).is_ok());

    const QString live = QDir(dir).filePath("org.example.python-repl");
    CHECK(QFileInfo::exists(live + "/NEW.txt"));
    CHECK(readFile(live + "/adapter.py").endsWith("# v2\n"));
    CHECK(hiddenEntries(dir).isEmpty());  // no staging, no moved-aside copy
    CHECK(scanExtensionsDirectory(dir).size() == 1);
}

TEST_CASE("a failed switch leaves the working version in place", "[install]") {
    QTemporaryDir root;
    const QString dir = QDir(root.path()).filePath("extensions");
    const QString v1 = copyPythonPackage(root.path(), "v1");
    REQUIRE(activateStaged(stage(v1, dir).unwrap()).is_ok());
    const QString live = QDir(dir).filePath("org.example.python-repl");
    const QString hashBefore = packageContentHash(live).unwrap();

    const QString v2 = copyPythonPackage(root.path(), "v2");
    writeFile(v2 + "/adapter.py", "print('v2')\n");
    const auto staged = stage(v2, dir);
    REQUIRE(staged.is_ok());

    // The step that puts the new version in place fails: the old one is moved back.
    InstallFileOps failing = defaultInstallFileOps();
    const QString staging = staged.unwrap().stagingPath;
    failing.rename = [&](const QString& from, const QString& to) {
        return from == staging ? false : QDir().rename(from, to);
    };
    const auto result = activateStaged(staged.unwrap(), failing);
    REQUIRE(result.is_err());
    CHECK(result.unwrap_err().code == "switch-failed");
    CHECK(packageContentHash(live).unwrap() == hashBefore);
    CHECK(scanExtensionsDirectory(dir).size() == 1);
    CHECK(scanExtensionsDirectory(dir)[0].valid());
    discardStaged(staged.unwrap());
    CHECK(hiddenEntries(dir).isEmpty());

    // Moving the old version aside fails at once: nothing changed.
    const auto again = stage(v2, dir);
    REQUIRE(again.is_ok());
    InstallFileOps noMove = defaultInstallFileOps();
    noMove.rename = [](const QString&, const QString&) { return false; };
    CHECK(activateStaged(again.unwrap(), noMove).is_err());
    CHECK(packageContentHash(live).unwrap() == hashBefore);
    discardStaged(again.unwrap());
}

TEST_CASE("a folder that holds another package blocks the install", "[install]") {
    QTemporaryDir root;
    const QString dir = QDir(root.path()).filePath("extensions");
    writeFile(dir + "/org.example.python-repl/manifest.json", "{ not a package");
    const auto result = stage(copyPythonPackage(root.path()), dir);
    REQUIRE(result.is_err());
    CHECK(result.unwrap_err().code == "folder-conflict");
    CHECK(hiddenEntries(dir).isEmpty());
}

TEST_CASE("a copy placed by hand under another folder name is replaced, not duplicated", "[install]") {
    QTemporaryDir root;
    const QString dir = QDir(root.path()).filePath("extensions");
    copyPythonPackage(dir, "python-repl");  // manual copy
    const auto staged = stage(copyPythonPackage(root.path()), dir);
    REQUIRE(staged.is_ok());
    CHECK(staged.unwrap().replacedFolders == QStringList{QDir(dir).filePath("python-repl")});
    REQUIRE(activateStaged(staged.unwrap()).is_ok());
    const auto scanned = scanExtensionsDirectory(dir);
    REQUIRE(scanned.size() == 1);
    CHECK(scanned[0].folderName == "org.example.python-repl");
    CHECK(scanned[0].valid());
}

// ---- interruption and recovery --------------------------------------------------------------

TEST_CASE("an interrupted install leaves the working version intact and is cleaned up", "[install]") {
    QTemporaryDir root;
    const QString dir = QDir(root.path()).filePath("extensions");
    REQUIRE(activateStaged(stage(copyPythonPackage(root.path(), "v1"), dir).unwrap()).is_ok());
    const QString live = QDir(dir).filePath("org.example.python-repl");
    const QString hashBefore = packageContentHash(live).unwrap();

    // A crash mid-copy: a partial staging folder is all that is left.
    writeFile(dir + "/.staging-deadbeef/manifest.json", "{ half");
    CHECK(scanExtensionsDirectory(dir).size() == 1);
    CHECK(packageContentHash(live).unwrap() == hashBefore);

    CHECK(cleanupInstallLeftovers(dir) == 1);
    CHECK(hiddenEntries(dir).isEmpty());
    CHECK(packageContentHash(live).unwrap() == hashBefore);
}

TEST_CASE("cleanup keeps staging folders in use", "[install]") {
    QTemporaryDir root;
    const QString dir = QDir(root.path()).filePath("extensions");
    writeFile(dir + "/.staging-mine/x", "1");
    writeFile(dir + "/.staging-stale/x", "1");
    CHECK(cleanupInstallLeftovers(dir, {dir + "/.staging-mine"}) == 1);
    CHECK(hiddenEntries(dir) == QStringList{".staging-mine"});
}

TEST_CASE("cleanup restores a version that was moved aside when the crash hit", "[install]") {
    QTemporaryDir root;
    const QString dir = QDir(root.path()).filePath("extensions");
    const QString live = QDir(dir).filePath("org.example.python-repl");
    REQUIRE(activateStaged(stage(copyPythonPackage(root.path(), "v1"), dir).unwrap()).is_ok());
    const QString hashBefore = packageContentHash(live).unwrap();

    SECTION("the new version never arrived: the old one comes back") {
        REQUIRE(QDir().rename(live, dir + "/.old-org.example.python-repl~abc123"));
        writeFile(dir + "/.staging-complete/manifest.json", "{}");
        CHECK(scanExtensionsDirectory(dir).isEmpty());
        CHECK(cleanupInstallLeftovers(dir) == 2);
        CHECK(packageContentHash(live).unwrap() == hashBefore);
        CHECK(scanExtensionsDirectory(dir).size() == 1);
        CHECK(hiddenEntries(dir).isEmpty());
    }
    SECTION("the new version arrived: the old copy is deleted") {
        writeFile(dir + "/.old-org.example.python-repl~abc123/manifest.json", "{}");
        CHECK(cleanupInstallLeftovers(dir) == 1);
        CHECK(packageContentHash(live).unwrap() == hashBefore);
        CHECK(hiddenEntries(dir).isEmpty());
    }
}

// ---- removal --------------------------------------------------------------------------------

TEST_CASE("removing deletes the package folder and nothing else", "[install]") {
    QTemporaryDir root;
    const QString dir = QDir(root.path()).filePath("extensions");
    const auto live = activateStaged(stage(copyPythonPackage(root.path()), dir).unwrap());
    REQUIRE(live.is_ok());
    writeFile(dir + "/other/keep.txt", "keep");

    CHECK_FALSE(removeInstalledPackage(dir, live.unwrap()).has_value());
    CHECK_FALSE(QFileInfo::exists(live.unwrap()));
    CHECK(QFileInfo::exists(dir + "/other/keep.txt"));
    CHECK(hiddenEntries(dir).isEmpty());

    // Outside the extensions folder, hidden names and missing folders are refused.
    writeFile(root.path() + "/outside/x", "x");
    CHECK(removeInstalledPackage(dir, root.path() + "/outside").has_value());
    CHECK(QFileInfo::exists(root.path() + "/outside/x"));
    CHECK(removeInstalledPackage(dir, dir + "/.staging-x").has_value());
    CHECK(removeInstalledPackage(dir, dir + "/missing").has_value());

    // A failing rename leaves the package where it was.
    const auto again = activateStaged(stage(copyPythonPackage(root.path(), "again"), dir).unwrap());
    REQUIRE(again.is_ok());
    InstallFileOps noMove = defaultInstallFileOps();
    noMove.rename = [](const QString&, const QString&) { return false; };
    CHECK(removeInstalledPackage(dir, again.unwrap(), noMove).has_value());
    CHECK(QFileInfo::exists(again.unwrap() + "/manifest.json"));
}

// ---- trust and interpreter choice in the provider registry ----------------------------------

namespace {

ReplProvider pythonProvider(const QString& packageDir) {
    const auto manifest = parseManifest(readFixture("packages/python-repl/manifest.json"));
    REQUIRE(manifest.is_ok());
    return externalReplProviders(manifest.unwrap(), packageDir, "linux").front();
}

QString makeExecutable(const QString& path) {
    writeFile(path, "#!/bin/sh\n");
    REQUIRE(QFile::setPermissions(path, QFile::permissions(path) | QFile::ExeOwner | QFile::ExeUser));
    return path;
}

}  // namespace

#if defined(Q_OS_UNIX)

TEST_CASE("an external provider is available only in the trust state the host reports", "[trust][repl-providers]") {
    QTemporaryDir root;
    const QString pkg = copyPythonPackage(root.path());
    const QString interpreter = makeExecutable(root.path() + "/bin/my-python");
    const ReplProvider provider = pythonProvider(pkg);

    ReplHostSettings host;
    host.interpreterFor = [&](const ExternalBackend&) { return interpreter; };
    TrustState state = TrustState::Untrusted;
    LaunchIdentity seen;
    host.externalTrust = [&](const ExternalBackend& b, const ResolvedLaunch& l) {
        seen = launchIdentityOf(b, l);
        return state;
    };

    const std::pair<TrustState, const char*> cases[] = {{TrustState::Untrusted, "untrusted"},
                                                         {TrustState::Changed, "changed"},
                                                         {TrustState::Unverifiable, "unverifiable"}};
    for (const auto& [s, code] : cases) {
        state = s;
        const ProviderAvailability a = providerAvailability(provider, host);
        CHECK_FALSE(a.available);
        CHECK(a.code == code);
    }
    state = TrustState::Trusted;
    CHECK(providerAvailability(provider, host).available);

    // The trust record sees the provider, its manifest launch and the chosen interpreter.
    CHECK(seen.providerId == "python");
    CHECK(seen.command == "python3");
    CHECK(seen.args == QStringList{"-u", "adapter.py"});
    CHECK(seen.interpreter == interpreter);

    // The development override trusts without a record, but still needs a launch that resolves.
    ReplHostSettings override;
    override.trustExternal = true;
    override.interpreterFor = host.interpreterFor;
    CHECK(providerAvailability(provider, override).available);
}

TEST_CASE("the chosen interpreter is the program; the validated adapter script is a separate argument",
          "[trust][repl-providers]") {
    QTemporaryDir root;
    const QString pkg = copyPythonPackage(root.path());
    const QString interpreter = makeExecutable(root.path() + "/bin/my-python");
    const ReplProvider provider = pythonProvider(pkg);

    ReplHostSettings host;
    host.trustExternal = true;
    host.interpreterFor = [&](const ExternalBackend&) { return interpreter; };
    const ReplSessionSpec spec = makeReplSessionSpec(provider, host);
    CHECK(spec.helperProgram == interpreter);
    REQUIRE(spec.arguments.size() == 2);
    CHECK(spec.arguments[0] == "-u");
    CHECK(spec.arguments[1] == QFileInfo(pkg + "/adapter.py").canonicalFilePath());

    SECTION("a chosen interpreter that is gone or not executable is reported, never silently replaced") {
        host.interpreterFor = [&](const ExternalBackend&) { return root.path() + "/bin/missing"; };
        const ProviderAvailability a = providerAvailability(provider, host);
        CHECK_FALSE(a.available);
        CHECK(a.code == "interpreter-invalid");
        CHECK(a.detail == root.path() + "/bin/missing");
        CHECK(makeReplSessionSpec(provider, host).helperProgram.isEmpty());
    }
    SECTION("no choice means PATH") {
        host.interpreterFor = [](const ExternalBackend&) { return QString(); };
        const auto resolved = resolveExternalLaunch(*provider.external(), host);
        CHECK(resolved.is_ok() == !QStandardPaths::findExecutable("python3").isEmpty());
    }
}

TEST_CASE("the launch identity of a package-relative command carries no interpreter", "[trust]") {
    ExternalBackend backend;
    backend.providerId = "x";
    backend.launch = ReplLaunchSpec{"bin/adapter", {"--quiet"}};
    ResolvedLaunch resolved;
    resolved.program = "/home/u/.local/share/Zinc/extensions/p/bin/adapter";
    const LaunchIdentity id = launchIdentityOf(backend, resolved);
    CHECK(id.interpreter.isEmpty());  // the program lives in the package: its hash covers it
    CHECK(id.command == "bin/adapter");
    backend.launch = ReplLaunchSpec{"python3", {}};
    resolved.program = "/usr/bin/python3";
    CHECK(launchIdentityOf(backend, resolved).interpreter == "/usr/bin/python3");
}

#endif
