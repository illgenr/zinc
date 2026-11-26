#include "extensions/ExtensionScan.hpp"
#include "fixtures.hpp"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

void copyFixture(const QString& package, const QDir& target, const QString& folder) {
    REQUIRE(target.mkpath(folder));
    for (const QString& name : {QStringLiteral("manifest.json"), QStringLiteral("main.scm")}) {
        REQUIRE(QFile::copy(fixturePath(package + "/" + name), target.filePath(folder + "/" + name)));
    }
}

void writeFile(const QString& path, const QByteArray& content) {
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(content);
}

QString firstCode(const ScannedExtension& scanned) {
    return scanned.issues.isEmpty() ? QString() : scanned.issues.front().code;
}

}  // namespace

TEST_CASE("scanning finds valid packages in folder order", "[extensions][scan]") {
    QTemporaryDir root;
    const QDir dir(root.path());
    copyFixture("packages/word-count", dir, "b-words");
    copyFixture("packages/sort-lines", dir, "a-lines");
    REQUIRE(dir.mkpath(".staging-123"));  // hidden folders are ignored
    writeFile(dir.filePath("stray-file.txt"), "not a package");

    const auto scanned = scanExtensionsDirectory(root.path());
    REQUIRE(scanned.size() == 2);
    CHECK(scanned[0].folderName == "a-lines");
    CHECK(scanned[0].valid());
    CHECK(scanned[0].manifest->id == "org.example.sort-lines");
    CHECK(scanned[1].manifest->id == "org.example.word-count");
    CHECK(scanned[1].folderPath == dir.filePath("b-words"));
}

TEST_CASE("a missing folder scans as empty", "[extensions][scan]") {
    CHECK(scanExtensionsDirectory(QString()).isEmpty());
    CHECK(scanExtensionsDirectory("/nonexistent/zinc/extensions").isEmpty());
}

TEST_CASE("broken packages are listed with their problem", "[extensions][scan]") {
    QTemporaryDir root;
    const QDir dir(root.path());

    REQUIRE(dir.mkpath("empty"));
    copyFixture("packages/sort-lines", dir, "no-entry");
    QFile::remove(dir.filePath("no-entry/main.scm"));
    copyFixture("packages/sort-lines", dir, "bad-json");
    writeFile(dir.filePath("bad-json/manifest.json"), "{ nope");
    copyFixture("packages/sort-lines", dir, "big-entry");
    writeFile(dir.filePath("big-entry/main.scm"), QByteArray(limits::kMaxSourceBytes + 1, ' '));
    copyFixture("packages/sort-lines", dir, "x-duplicate");

    const auto scanned = scanExtensionsDirectory(root.path());
    REQUIRE(scanned.size() == 5);
    CHECK(firstCode(scanned[0]) == "invalid-json");   // bad-json
    CHECK(firstCode(scanned[1]) == "too-large");      // big-entry
    CHECK(scanned[1].manifest.has_value());
    CHECK(firstCode(scanned[2]) == "missing-file");   // empty
    CHECK(firstCode(scanned[3]) == "missing-file");   // no-entry
    CHECK(scanned[3].issues.front().path == "main.scm");
    // big-entry and no-entry already claimed the ID (invalid or not), so this one repeats it.
    CHECK(firstCode(scanned[4]) == "duplicate-id");
    for (const auto& s : scanned) CHECK_FALSE(s.valid());
}

#if !defined(Q_OS_WIN)
TEST_CASE("linked folders and files are refused", "[extensions][scan]") {
    QTemporaryDir root;
    QTemporaryDir elsewhere;
    const QDir dir(root.path());
    copyFixture("packages/sort-lines", QDir(elsewhere.path()), "real");
    REQUIRE(QFile::link(elsewhere.path() + "/real", dir.filePath("linked-folder")));

    copyFixture("packages/word-count", dir, "linked-entry");
    QFile::remove(dir.filePath("linked-entry/main.scm"));
    REQUIRE(QFile::link(elsewhere.path() + "/real/main.scm", dir.filePath("linked-entry/main.scm")));

    REQUIRE(QFile::link(elsewhere.path() + "/missing", dir.filePath("dangling")));

    const auto scanned = scanExtensionsDirectory(root.path());
    REQUIRE(scanned.size() == 3);
    CHECK(firstCode(scanned[0]) == "symlink");  // dangling
    CHECK(firstCode(scanned[1]) == "symlink");  // linked-entry/main.scm
    CHECK(firstCode(scanned[2]) == "symlink");  // linked-folder
}
#endif
