#include "WorkspaceDirectory.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUuid>

namespace zinc::ui {
namespace {
const QStringList ownedDirectories = {".zinc", ".zinc/attachments", ".zinc/local", "files", "links"};

bool exists(const QString& path) {
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}

QString readStorageId(const QByteArray& metadata) {
    const auto document = QJsonDocument::fromJson(metadata);
    const auto object = document.object();
    if (!document.isObject() || object.value("formatVersion").toDouble() != 1.0)
        return {};
    const auto id = object.value("storageId").toString();
    return QUuid(id).isNull() ? QString() : id;
}

QString validatedStorageId(const QDir& root, QString& error) {
    QString id;
    const auto metadataPath = root.filePath(".zinc/workspace.json");
    for (const auto& name : ownedDirectories) {
        const QFileInfo info(root.filePath(name));
        if (!info.isDir() || info.isSymLink() || !info.isWritable()) {
            error = WorkspaceDirectory::tr("Workspace directory is missing, redirected, or not writable: %1").arg(name);
            return {};
        }
    }
    QFile metadata(metadataPath);
    if (QFileInfo(metadataPath).isSymLink() || !metadata.open(QIODevice::ReadOnly)
        || (id = readStorageId(metadata.readAll())).isEmpty()) {
        error = WorkspaceDirectory::tr("Invalid or unsupported workspace metadata.");
        return {};
    }
    const QFileInfo database(root.filePath(".zinc/zinc.db"));
    if (database.isSymLink() || (database.exists() && (!database.isFile() || !database.isWritable()))) {
        error = WorkspaceDirectory::tr("Workspace database must be a writable local file.");
        return {};
    }
    return id;
}

bool checkExistingDatabase(const QDir& root, QString& error) {
    const QFileInfo database(root.filePath(".zinc/zinc.db"));
    if (!database.exists() || !database.isFile() || database.isSymLink() || !database.isWritable()) {
        error = WorkspaceDirectory::tr("Workspace database does not exist: %1").arg(root.filePath(".zinc/zinc.db"));
        return false;
    }
    return true;
}
}

WorkspaceDirectory::WorkspaceDirectory(QString root, QString storageId, std::unique_ptr<QLockFile> lock)
    : m_root(std::move(root)), m_storageId(std::move(storageId)), m_lock(std::move(lock)) {}

QString WorkspaceDirectory::databasePath() const { return QDir(m_root).filePath(".zinc/zinc.db"); }
QString WorkspaceDirectory::attachmentsPath() const { return QDir(m_root).filePath(".zinc/attachments"); }

bool WorkspaceDirectory::validate(QString& error) const {
    error.clear();
    const QFileInfo selected(m_root);
    if (!selected.isDir() || !selected.isWritable()) {
        error = tr("Select an existing writable local directory.");
        return false;
    }
    const auto id = validatedStorageId(QDir(m_root), error);
    if (id.isEmpty()) return false;
    if (id != m_storageId) {
        error = tr("Workspace identity has changed; close the workspace before reopening it.");
        return false;
    }
    return true;
}

std::unique_ptr<WorkspaceDirectory> WorkspaceDirectory::openExisting(const QString& directory, QString& error) {
    return open(directory, error, false, OpenMode::ExistingOnly);
}

std::unique_ptr<WorkspaceDirectory> WorkspaceDirectory::open(const QString& directory,
                                                             QString& error,
                                                             bool legacyMigration,
                                                             OpenMode mode) {
    error.clear();
    if (!legacyMigration && exists(QDir(directory).filePath(".zinc-legacy-migration"))) {
        error = tr("Legacy migration is incomplete; restart Zinc to retry it.");
        return nullptr;
    }
    const QFileInfo selected(directory);
    if (!selected.exists() || !selected.isDir() || !selected.isWritable()) {
        error = tr("Select an existing writable local directory.");
        return nullptr;
    }
    const QDir root(selected.canonicalFilePath());
    const auto metadataPath = root.filePath(".zinc/workspace.json");
    const bool reopening = exists(metadataPath);
    if (mode == OpenMode::ExistingOnly && !reopening) {
        error = tr("Workspace directory has not been initialized: %1").arg(root.absolutePath());
        return nullptr;
    }
    QString id;
    if (reopening) {
        id = validatedStorageId(root, error);
        if (id.isEmpty()) return nullptr;
        if (mode == OpenMode::ExistingOnly && !checkExistingDatabase(root, error)) {
            return nullptr;
        }
    } else {
        for (const auto& name : {".zinc", "files", "links"}) {
            if (exists(root.filePath(name))) {
                error = tr("Workspace path already exists: %1").arg(QString(name));
                return nullptr;
            }
        }
    }

    auto lock = std::make_unique<QLockFile>(root.filePath(".zinc-workspace.lock"));
    lock->setStaleLockTime(0);
    if (!lock->tryLock()) {
        error = tr("Cannot lock workspace; it may already be open in another Zinc process.");
        return nullptr;
    }
    if (mode == OpenMode::ExistingOnly) {
        id = validatedStorageId(root, error);
        if (id.isEmpty() || !checkExistingDatabase(root, error)) return nullptr;
    } else if (!reopening) {
        QStringList created;
        const auto rollback = [&] {
            for (auto it = created.crbegin(); it != created.crend(); ++it)
                QDir().rmdir(root.filePath(*it));
        };
        for (const auto& name : ownedDirectories) {
            // mkdir refuses collisions, including a competing creator after validation.
            if (!QDir().mkdir(root.filePath(name))) {
                rollback();
                error = tr("Cannot create workspace directory: %1").arg(name);
                return nullptr;
            }
            created.append(name);
        }
        id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto bytes = QJsonDocument(QJsonObject{{"formatVersion", 1}, {"storageId", id}}).toJson();
        QSaveFile metadata(metadataPath);
        if (!metadata.open(QIODevice::WriteOnly) || metadata.write(bytes) != bytes.size() || !metadata.commit()) {
            metadata.cancelWriting();
            rollback();
            error = tr("Cannot write workspace metadata.");
            return nullptr;
        }
    }
    return std::unique_ptr<WorkspaceDirectory>(new WorkspaceDirectory(root.absolutePath(), id, std::move(lock)));
}

} // namespace zinc::ui
