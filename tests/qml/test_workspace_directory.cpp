#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include "ui/WorkspaceDirectory.hpp"

using zinc::ui::WorkspaceDirectory;

namespace {
void writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    REQUIRE(file.write(bytes) == bytes.size());
}
}

TEST_CASE("Workspace creation preserves unrelated files and reopens with stable identity", "[workspace]") {
    QTemporaryDir temporary;
    REQUIRE(temporary.isValid());
    writeFile(temporary.filePath("notes.txt"), "unrelated");
    QString error;
    auto workspace = WorkspaceDirectory::open(temporary.path(), error);
    REQUIRE(workspace);
    REQUIRE(error.isEmpty());
    const auto id = workspace->storageId();
    REQUIRE_FALSE(id.isEmpty());
    REQUIRE(workspace->databasePath() == temporary.filePath(".zinc/zinc.db"));
    REQUIRE(QDir(workspace->attachmentsPath()).exists());
    REQUIRE(QDir(temporary.filePath("files")).exists());
    REQUIRE(QDir(temporary.filePath("links")).exists());
    QFile unrelated(temporary.filePath("notes.txt"));
    REQUIRE(unrelated.open(QIODevice::ReadOnly));
    REQUIRE(unrelated.readAll() == "unrelated");
    workspace.reset();
    workspace = WorkspaceDirectory::open(temporary.path(), error);
    REQUIRE(workspace);
    REQUIRE(workspace->storageId() == id);
}

TEST_CASE("Workspace lock prevents independent writers and releases on close", "[workspace]") {
    QTemporaryDir temporary;
    QString error;
    auto first = WorkspaceDirectory::open(temporary.path(), error);
    REQUIRE(first);
    REQUIRE_FALSE(WorkspaceDirectory::open(temporary.path(), error));
    REQUIRE_FALSE(error.isEmpty());
    first.reset();
    REQUIRE(WorkspaceDirectory::open(temporary.path(), error));
}

TEST_CASE("Active workspace validation rejects changed storage identity", "[workspace]") {
    QTemporaryDir temporary;
    QString error;
    auto workspace = WorkspaceDirectory::open(temporary.path(), error);
    REQUIRE(workspace);
    REQUIRE(workspace->validate(error));
    const auto originalId = workspace->storageId();
    writeFile(temporary.filePath(".zinc/workspace.json"),
        "{\"formatVersion\":1,\"storageId\":\"a30abf1e-8792-49e8-ac04-53603e64449c\"}");
    REQUIRE_FALSE(workspace->validate(error));
    REQUIRE(error.contains("identity"));
    REQUIRE(workspace->storageId() == originalId);
    REQUIRE_FALSE(WorkspaceDirectory::open(temporary.path(), error));
    REQUIRE(error.contains("lock"));
}

TEST_CASE("Workspace rejects conflicting owned paths without modifying them", "[workspace]") {
    for (const auto& name : {".zinc", "files", "links"}) {
        QTemporaryDir temporary;
        REQUIRE(QDir().mkpath(temporary.filePath(name)));
        writeFile(temporary.filePath(QString(name) + "/keep"), "original");
        QString error;
        REQUIRE_FALSE(WorkspaceDirectory::open(temporary.path(), error));
        REQUIRE_FALSE(error.isEmpty());
        REQUIRE(QFile::exists(temporary.filePath(QString(name) + "/keep")));
        REQUIRE_FALSE(QFile::exists(temporary.filePath(".zinc/workspace.json")));
    }
}

TEST_CASE("Workspace rejects invalid or future metadata without creating paths", "[workspace]") {
    for (const auto& metadata : {QByteArray("invalid"), QByteArray("{\"formatVersion\":2,\"storageId\":\"future\"}"),
                                 QByteArray("{\"formatVersion\":1,\"storageId\":\"\"}")}) {
        QTemporaryDir temporary;
        REQUIRE(QDir().mkpath(temporary.filePath(".zinc")));
        writeFile(temporary.filePath(".zinc/workspace.json"), metadata);
        QString error;
        REQUIRE_FALSE(WorkspaceDirectory::open(temporary.path(), error));
        REQUIRE_FALSE(error.isEmpty());
        REQUIRE_FALSE(QDir(temporary.filePath("files")).exists());
        QFile file(temporary.filePath(".zinc/workspace.json"));
        REQUIRE(file.open(QIODevice::ReadOnly));
        REQUIRE(file.readAll() == metadata);
    }
}

TEST_CASE("Workspace requires an existing local directory", "[workspace]") {
    QTemporaryDir temporary;
    QString error;
    REQUIRE_FALSE(WorkspaceDirectory::open(temporary.filePath("missing"), error));
    REQUIRE_FALSE(QDir(temporary.filePath("missing")).exists());
    REQUIRE_FALSE(WorkspaceDirectory::open("content://provider/folder", error));
}

TEST_CASE("Moving a workspace retains its storage identity", "[workspace]") {
    QTemporaryDir temporary;
    REQUIRE(QDir().mkdir(temporary.filePath("before")));
    QString error;
    auto workspace = WorkspaceDirectory::open(temporary.filePath("before"), error);
    REQUIRE(workspace);
    const auto id = workspace->storageId();
    workspace.reset();
    REQUIRE(QDir().rename(temporary.filePath("before"), temporary.filePath("after")));
    workspace = WorkspaceDirectory::open(temporary.filePath("after"), error);
    REQUIRE(workspace);
    REQUIRE(workspace->storageId() == id);
}

TEST_CASE("Reopening rejects missing or redirected owned directories", "[workspace]") {
    QTemporaryDir temporary;
    QString error;
    auto workspace = WorkspaceDirectory::open(temporary.path(), error);
    REQUIRE(workspace);
    workspace.reset();
    REQUIRE(QDir().rmdir(temporary.filePath("files")));
    REQUIRE_FALSE(WorkspaceDirectory::open(temporary.path(), error));
    REQUIRE_FALSE(error.isEmpty());
}
