#include "DataStore.hpp"
#include "WorkspaceDirectory.hpp"
#include "MarkdownBlocks.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSqlQuery>
#include <QUuid>
#include <QThread>
#include <atomic>
#include <optional>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QDateTime>
#include <QJsonArray>
#include <QSet>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QDebug>
#include <QSettings>
#include <algorithm>

namespace zinc::ui {
namespace {
// Keep the initial copy envelope small enough for one bounded encrypted message.
constexpr int documentByteLimit = 256 * 1024;
constexpr int documentEntryLimit = 512;
constexpr int documentPayloadLimit = 512 * 1024;
constexpr int documentStateLimit = 128;

bool zincOwnedName(const QString& name) {
    return name == ".zinc" || name == ".zinc-workspace.lock" || name == ".zinc-legacy-migration";
}

bool documentNameAllowed(const QString& name) {
    static const QRegularExpression invalid(R"([<>:"/\\|?*\x00-\x1f])");
    static const QRegularExpression reserved(R"(^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$))",
                                            QRegularExpression::CaseInsensitiveOption);
    return !name.isEmpty() && name != "." && name != ".." && name.size() <= 255
        && !name.endsWith('.') && !name.endsWith(' ') && !invalid.match(name).hasMatch()
        && !reserved.match(name).hasMatch() && name.compare(".zinc", Qt::CaseInsensitive) != 0
        && name.compare(".zinc-workspace.lock", Qt::CaseInsensitive) != 0
        && name.compare(".zinc-legacy-migration", Qt::CaseInsensitive) != 0;
}

bool canonicalUuid(const QString& id) {
    return !QUuid(id).isNull() && QUuid(id).toString(QUuid::WithoutBraces) == id;
}

// A head is a tree hash, or a tombstone of one.
bool validHead(const QString& head) {
    static const QRegularExpression pattern("^(deleted:)?[0-9a-f]{64}$");
    return pattern.match(head).hasMatch();
}

std::optional<QStringList> parseHeads(const QJsonValue& value) {
    if (value.isUndefined()) return QStringList{};
    if (!value.isArray() || value.toArray().size() > documentStateLimit) return std::nullopt;
    QStringList heads;
    for (const auto& head : value.toArray()) {
        if (!head.isString() || !validHead(head.toString())) return std::nullopt;
        heads.append(head.toString());
    }
    return heads;
}

// The single tree-hash definition shared by imports, Refresh, payloads, verification and versions.
void addTreeEntry(QCryptographicHash& tree, const QString& path, bool directory) {
    const auto encoded = path.toUtf8();
    tree.addData(QByteArray::number(encoded.size()) + ':' + encoded + (directory ? 'D' : 'F'));
}

QString entriesHash(const QJsonArray& entries, const QList<QByteArray>& bytes) {
    QCryptographicHash tree(QCryptographicHash::Sha256);
    for (int i = 0; i < entries.size(); ++i) {
        const auto entry = entries[i].toObject();
        const bool directory = entry.value("directory").toBool();
        addTreeEntry(tree, entry.value("path").toString(), directory);
        if (!directory) tree.addData(QCryptographicHash::hash(bytes.value(i), QCryptographicHash::Sha256));
    }
    return QString::fromLatin1(tree.result().toHex());
}

struct TreeWalk {
    bool portable = false;  // imports reject names that transfers cannot carry
    qint64 budget = -1;     // remaining file bytes; negative is unlimited
};

bool processDocumentEntry(const QString& source, const QString& destination, const QString& relative,
               QCryptographicHash& hash, QString& error, const std::atomic_bool& cancelled, TreeWalk& walk) {
    if (cancelled.load()) return false;
    const QFileInfo info(source);
    if (info.isSymLink() || (!info.isDir() && !info.isFile())) {
        error = DataStore::tr("Remove symbolic links or unsupported entries before copying or checking: %1").arg(source);
        return false;
    }
    if (walk.portable && (!documentNameAllowed(info.fileName()) || relative.size() > 1024 || relative.count('/') > 64)) {
        error = DataStore::tr("Rename \"%1\" before copying: synced workspace files need portable names "
                "(no < > : \" / \\ | ? * or control characters, reserved device names, or trailing dots or spaces) "
                "and paths up to 1024 characters and 64 levels.").arg(relative);
        return false;
    }
    addTreeEntry(hash, relative, info.isDir());
    if (info.isDir()) {
        if (!destination.isEmpty() && !QDir().mkdir(destination)) {
            error = DataStore::tr("Cannot create copied folder: %1").arg(destination);
            return false;
        }
        const auto children = QDir(source).entryInfoList(
            QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
        if (!info.isReadable()) {
            error = DataStore::tr("Cannot read source folder: %1").arg(source);
            return false;
        }
        QSet<QString> folded;
        for (const auto& child : children) {
            if (zincOwnedName(child.fileName())) continue;
            const auto childRelative = relative + '/' + child.fileName();
            if (walk.portable && folded.contains(child.fileName().toCaseFolded())) {
                error = DataStore::tr("Rename files whose names differ only by letter case before copying: %1").arg(childRelative);
                return false;
            }
            folded.insert(child.fileName().toCaseFolded());
            if (!processDocumentEntry(child.filePath(), destination.isEmpty() ? QString() : QDir(destination).filePath(child.fileName()),
                           childRelative, hash, error, cancelled, walk)) return false;
        }
        if (QFileInfo(source).lastModified() != info.lastModified()) {
            error = DataStore::tr("Folder changed while checking it; retry: %1").arg(source);
            return false;
        }
        return true;
    }
    if (walk.budget >= 0) {
        if (info.size() > walk.budget) {
            error = DataStore::tr("Document exceeds the transfer size limit: %1").arg(source);
            return false;
        }
        walk.budget -= info.size();
    }
    QFile input(source), output(destination);
    if (!input.open(QIODevice::ReadOnly)
        || (!destination.isEmpty() && !output.open(QIODevice::WriteOnly | QIODevice::NewOnly))) {
        error = (destination.isEmpty() ? DataStore::tr("Cannot read file: %1") : DataStore::tr("Cannot copy file: %1")).arg(source);
        return false;
    }
    QCryptographicHash fileHash(QCryptographicHash::Sha256);
    while (!input.atEnd()) {
        if (cancelled.load()) return false;
        const auto bytes = input.read(1024 * 1024);
        if (input.error() != QFileDevice::NoError || (!destination.isEmpty() && output.write(bytes) != bytes.size())) {
            error = (destination.isEmpty() ? DataStore::tr("Cannot finish reading file: %1")
                                            : DataStore::tr("Cannot finish copying file: %1")).arg(source);
            return false;
        }
        fileHash.addData(bytes);
    }
    if (!destination.isEmpty() && !output.flush()) { error = DataStore::tr("Cannot flush copied file: %1").arg(destination); return false; }
    const QFileInfo after(source);
    if (after.isSymLink() || after.size() != info.size() || after.lastModified() != info.lastModified()) {
        error = DataStore::tr("File changed while checking it; retry: %1").arg(source);
        return false;
    }
    hash.addData(fileHash.result());
    return true;
}

QString treeHashOf(const QString& source, const QString& rootName, qint64 budget = -1) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QString error;
    const std::atomic_bool never{false};
    TreeWalk walk{false, budget};
    if (source.isEmpty() || !processDocumentEntry(source, {}, rootName, hash, error, never, walk)) return {};
    return QString::fromLatin1(hash.result().toHex());
}

bool collectDocument(const QString& source, const QString& path, QJsonArray& entries,
                     QCryptographicHash& hash, int& byteCount, int byteLimit) {
    const QFileInfo info(source);
    if (info.canonicalFilePath() != info.absoluteFilePath() || info.isSymLink() || !info.isReadable() || (!info.isDir() && !info.isFile())
        || !documentNameAllowed(info.fileName()) || path.size() > 1024
        || path.count('/') > 64 || entries.size() >= documentEntryLimit) return false;
    addTreeEntry(hash, path, info.isDir());
    QJsonObject entry{{"path", path}, {"directory", info.isDir()}};
    if (info.isFile()) {
        QFile file(source);
        if (info.size() > byteLimit - byteCount || !file.open(QIODevice::ReadOnly)) return false;
        const auto bytes = file.read(byteLimit - byteCount + 1);
        if (file.error() != QFileDevice::NoError || !file.atEnd()
            || bytes.size() > byteLimit - byteCount) return false;
        byteCount += int(bytes.size());
        entry["bytes"] = QString::fromLatin1(bytes.toBase64());
        hash.addData(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256));
    }
    entries.append(entry);
    if (info.isDir()) {
        for (const auto& child : QDir(source).entryInfoList(
                 QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name)) {
            if (!collectDocument(child.filePath(), path + '/' + child.fileName(), entries, hash, byteCount, byteLimit)) return false;
        }
    }
    const QFileInfo after(source);
    return after.canonicalFilePath() == after.absoluteFilePath() && !after.isSymLink() && after.isDir() == info.isDir() && after.size() == info.size()
        && after.lastModified() == info.lastModified();
}

// A keep-both version is a separate managed copy with a deterministic identity derived from the
// original's ID and content hash, so every device preserving the same content converges on one document.
QJsonObject versionPayloadFrom(const QJsonObject& document) {
    const auto id = document.value("documentId").toString();
    const auto name = document.value("name").toString();
    const auto head = document.value("contentHash").toString();
    const auto suffix = document.value("directory").toBool() ? QString{} : QFileInfo(name).suffix();
    const auto extension = suffix.isEmpty() ? QString{} : "." + suffix;
    const auto stem = name.left(name.size() - extension.size());
    const auto versionName = stem.left(140) + " (version " + head.left(12) + ")" + extension;
    QJsonArray entries;
    QList<QByteArray> bytes;
    for (const auto& value : document.value("entries").toArray()) {
        auto entry = value.toObject();
        entry["path"] = versionName + entry.value("path").toString().mid(name.size());
        entries.append(entry);
        bytes.append(entry.value("directory").toBool() ? QByteArray{}
            : QByteArray::fromBase64(entry.value("bytes").toString().toLatin1()));
    }
    return QJsonObject{{"documentId", QUuid::createUuidV5(QUuid(id), head.toUtf8()).toString(QUuid::WithoutBraces)},
        {"name", versionName}, {"directory", document.value("directory")}, {"entries", entries},
        {"contentHash", entriesHash(entries, bytes)}, {"versionOf", id}, {"versionHash", head}};
}

QJsonArray toJsonArray(const QStringList& values) {
    QJsonArray array;
    for (const auto& value : values) array.append(value);
    return array;
}

QString childName(const QString& directory) {
    const auto children = QDir(directory).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    return children.size() == 1 ? children[0] : QString();
}

bool stagingDirectory(const WorkspaceDirectory& workspace, QString& path, QString& error) {
    if (!workspace.validate(error)) return false;
    path = QDir(workspace.rootPath()).filePath(".zinc/local/document-staging");
    const QFileInfo info(path);
    if (info.isSymLink() || (info.exists() && !info.isDir()) || !QDir().mkpath(path)) {
        error = DataStore::tr("Managed-document staging must be a writable local directory.");
        return false;
    }
    return true;
}

bool exists(const QString& path) {
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}
}

struct DataStore::DocumentCopy {
    QString id, name, source, staged, destination, hash, error, session, root;
    QString versionOf, versionHash;
    bool refresh = false;
    QVariantList documents;
    QVariantMap hashes;
    std::atomic_bool cancelled{false};
    QThread* thread = nullptr;
};

QVariantList DataStore::workspaceDocuments() const {
    QVariantList documents;
    if (!m_workspace || !m_ready) return documents;
    QSqlQuery query(m_db);
    if (!query.exec("SELECT id, name, is_directory, content_hash FROM workspace_documents "
                    "WHERE state = 'ready' ORDER BY name COLLATE NOCASE, id")) return documents;
    while (query.next()) {
        const auto id = query.value(0).toString();
        const auto name = query.value(1).toString();
        documents.append(QVariantMap{{"documentId", id}, {"name", name},
            {"relativePath", id + '/' + name}, {"isDirectory", query.value(2).toBool()},
            {"contentHash", query.value(3).toString()}});
    }
    return documents;
}

QStringList DataStore::workspaceTombstoneIds() const {
    QStringList ids;
    if (!m_workspace || !m_ready) return ids;
    QSqlQuery query(m_db);
    if (!query.exec("SELECT id FROM workspace_documents WHERE state = 'deleted' ORDER BY name COLLATE NOCASE, id")) return ids;
    while (query.next()) ids.append(query.value(0).toString());
    return ids;
}

QString DataStore::trashRoot() const {
    if (!m_workspace) return {};
    const auto path = QDir(m_workspace->rootPath()).filePath(".zinc/trash");
    const QFileInfo info(path);
    if (info.isSymLink() || (info.exists() && !info.isDir()) || !QDir().mkpath(path)) return {};
    return path;
}

QVariantList DataStore::trashedDocuments() const {
    QVariantList documents;
    if (!m_workspace || !m_ready) return documents;
    const auto trash = QDir(m_workspace->rootPath()).filePath(".zinc/trash");
    if (QFileInfo(trash).isSymLink()) return documents;
    QSqlQuery query(m_db);
    if (!query.exec("SELECT id, name, is_directory, trash_entry FROM workspace_documents "
                    "WHERE state = 'deleted' AND trash_entry != '' ORDER BY name COLLATE NOCASE, id")) return documents;
    while (query.next()) {
        const auto id = query.value(0).toString();
        const auto entry = QDir(trash).filePath(id + '/' + query.value(3).toString());
        if (!canonicalUuid(id) || !canonicalUuid(query.value(3).toString()) || QFileInfo(entry).isSymLink()
            || childName(entry).isEmpty()) continue;
        documents.append(QVariantMap{{"documentId", id}, {"name", query.value(1).toString()},
            {"isDirectory", query.value(2).toBool()}});
    }
    return documents;
}

int DataStore::trashRetentionDays() const {
    auto settings = syncSettings();
    return std::clamp(settings ? settings->value(QStringLiteral("Workspace/trashRetentionDays"), 7).toInt() : 7, 0, 36500);
}

void DataStore::setTrashRetentionDays(int days) {
    days = std::clamp(days, 0, 36500);
    if (days == trashRetentionDays() || !writeSyncSetting(QStringLiteral("Workspace/trashRetentionDays"), days)) return;
    emit trashRetentionDaysChanged();
}

// Run on workspace open, after recovery: remove trash entries (<trash>/<document id|external-edits>/<entry>)
// last changed before the retention cutoff. Entries an unfinished replace/delete still references are kept.
// A purged deleted document keeps its tombstone so the deletion still syncs, but leaves the Trash list.
void DataStore::purgeExpiredTrash() {
    const int days = trashRetentionDays();
    if (days <= 0 || !m_workspace || !m_ready) return;
    const auto trash = QDir(m_workspace->rootPath()).filePath(".zinc/trash");
    const QFileInfo root(trash);
    if (!root.isDir() || root.isSymLink()) return;
    QSet<QString> pending;
    QSqlQuery query(m_db);
    if (!query.exec("SELECT id, trash_entry FROM workspace_documents "
                    "WHERE state IN ('replacing', 'deleting') AND trash_entry != ''")) return;
    while (query.next()) pending.insert(query.value(0).toString() + '/' + query.value(1).toString());
    query.finish();
    const auto cutoff = QDateTime::currentDateTimeUtc().addDays(-days);
    const auto filter = QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::NoSymLinks;
    bool listed = false;
    for (const auto& group : QDir(trash).entryInfoList(filter)) {
        if (group.fileName() != "external-edits" && !canonicalUuid(group.fileName())) continue;
        for (const auto& entry : QDir(group.filePath()).entryInfoList(filter)) {
            if (!canonicalUuid(entry.fileName()) || entry.lastModified() >= cutoff
                || pending.contains(group.fileName() + '/' + entry.fileName())) continue;
            // Unlist first: a partial removal must never be offered for Restore; leftovers go next open.
            QSqlQuery unlist(m_db);
            unlist.prepare("UPDATE workspace_documents SET trash_entry = '' WHERE id = ? AND state = 'deleted' AND trash_entry = ?");
            unlist.addBindValue(group.fileName());
            unlist.addBindValue(entry.fileName());
            if (!unlist.exec()) continue;
            listed = listed || unlist.numRowsAffected() > 0;
            if (!QDir(entry.filePath()).removeRecursively())
                qWarning() << "DataStore: Cannot purge expired trash entry" << entry.filePath();
        }
        QDir().rmdir(group.filePath()); // only when now empty
    }
    if (listed) emit workspaceDocumentsChanged();
}

DataStore::DocumentStates DataStore::documentStates(const QString& documentId) const {
    DocumentStates states;
    QSqlQuery query(m_db);
    query.prepare("SELECT head, kind FROM workspace_document_states WHERE document_id = ? "
                  "ORDER BY recorded_at DESC, rowid DESC");
    query.addBindValue(documentId);
    if (!query.exec()) return states;
    while (query.next()) {
        auto& list = query.value(1).toString() == "ancestor" ? states.ancestors : states.preserved;
        if (list.size() < documentStateLimit) list.append(query.value(0).toString());
    }
    return states;
}

// Heads are given most recent first; ancestors win over preserved for the same head.
bool DataStore::recordDocumentStates(const QString& documentId, const QStringList& heads, const QString& kind) {
    const auto now = QDateTime::currentMSecsSinceEpoch();
    for (auto it = heads.crbegin(); it != heads.crend(); ++it) {
        if (!validHead(*it)) continue;
        QSqlQuery upsert(m_db);
        upsert.prepare("INSERT INTO workspace_document_states(document_id, head, kind, recorded_at) VALUES(?, ?, ?, ?) "
                       "ON CONFLICT(document_id, head) DO UPDATE SET recorded_at = excluded.recorded_at, "
                       "kind = CASE WHEN workspace_document_states.kind = 'ancestor' THEN 'ancestor' ELSE excluded.kind END");
        upsert.addBindValue(documentId);
        upsert.addBindValue(*it);
        upsert.addBindValue(kind);
        upsert.addBindValue(now);
        if (!upsert.exec()) return false;
    }
    QSqlQuery trim(m_db);
    trim.prepare("DELETE FROM workspace_document_states WHERE document_id = ? AND kind = ? AND rowid NOT IN "
                 "(SELECT rowid FROM workspace_document_states WHERE document_id = ? AND kind = ? "
                 "ORDER BY recorded_at DESC, rowid DESC LIMIT ?)");
    trim.addBindValue(documentId); trim.addBindValue(kind);
    trim.addBindValue(documentId); trim.addBindValue(kind);
    trim.addBindValue(documentStateLimit);
    return trim.exec();
}

// Actual current head without emitting errors: hashes bytes on disk, bounded by the transfer limit.
QString DataStore::currentDocumentHead(const QString& documentId) const {
    if (!m_workspace || !m_ready) return {};
    QSqlQuery row(m_db);
    row.prepare("SELECT name, state, content_hash FROM workspace_documents WHERE id = ?");
    row.addBindValue(documentId);
    if (!row.exec() || !row.next()) return {};
    const auto name = row.value(0).toString();
    const auto state = row.value(1).toString();
    if (state == "deleted") return row.value(2).toString();
    if (state != "ready") return {};
    return treeHashOf(workspaceFilePath(documentId + '/' + name), name, kChunkedDocumentByteLimit);
}

std::shared_ptr<DataStore::DocumentCopy> DataStore::prepareDocumentCopy(const QUrl& source) {
    if (documentImportBusy() || !m_workspace || !m_ready || !source.isLocalFile()) {
        emit error(tr("Open a workspace and select a local file or folder to copy."));
        return {};
    }
    QString staging, failure;
    if (!stagingDirectory(*m_workspace, staging, failure)) { emit error(failure); return {}; }
    const QFileInfo info(source.toLocalFile());
    const auto name = info.fileName();
    const auto path = info.canonicalFilePath();
    const auto root = m_workspace->rootPath();
    if (path.isEmpty() || name.isEmpty() || name == "." || name == ".." || info.isSymLink()
        || path == root || root.startsWith(path + '/')
        || path == root + "/files" || path == root + "/.zinc" || path == root + "/links"
        || path.startsWith(root + "/files/") || path.startsWith(root + "/.zinc/")
        || path.startsWith(root + "/links/")) {
        emit error(tr("Select a source outside Zinc-owned paths, without symbolic links or recursive workspace copies."));
        return {};
    }
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QFileInfo existing(QDir(root).filePath("files/" + name));
    QSqlQuery collision(m_db);
    collision.prepare("SELECT 1 FROM workspace_documents WHERE name = ? COLLATE NOCASE AND state != 'deleted'");
    collision.addBindValue(name);
    if (existing.exists() || existing.isSymLink() || !collision.exec() || collision.next()) {
        emit error(tr("A workspace file with that name already exists; nothing was overwritten."));
        return {};
    }
    const auto staged = QDir(staging).filePath(id);
    const auto destination = QDir(root).filePath("files/" + id);
    QSqlQuery insert(m_db);
    insert.prepare("INSERT INTO workspace_documents(id, name, is_directory, state) VALUES(?, ?, ?, 'staging')");
    insert.addBindValue(id);
    insert.addBindValue(name);
    insert.addBindValue(info.isDir());
    if (!insert.exec()) {
        emit error(tr("Cannot register this copy."));
        return {};
    }
    auto copy = std::make_shared<DocumentCopy>();
    copy->id = id;
    copy->name = name;
    copy->source = info.filePath();
    copy->staged = staged;
    copy->destination = destination;
    return copy;
}

void DataStore::stageDocumentCopy(const std::shared_ptr<DocumentCopy>& copy) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    TreeWalk walk{true, -1};
    if (!QDir().mkdir(copy->staged)
        || !processDocumentEntry(copy->source, QDir(copy->staged).filePath(copy->name), copy->name,
                      hash, copy->error, copy->cancelled, walk)) {
        if (!copy->cancelled.load() && copy->error.isEmpty()) copy->error = tr("Cannot create document staging folder.");
    } else {
        copy->hash = QString::fromLatin1(hash.result().toHex());
    }
    if (copy->cancelled.load() || !copy->error.isEmpty()) QDir(copy->staged).removeRecursively();
}

QString DataStore::finishDocumentCopy(const std::shared_ptr<DocumentCopy>& copy) {
    const auto& id = copy->id;
    const auto& staged = copy->staged;
    const auto& destination = copy->destination;
    auto failure = copy->error;
    const auto abort = [&] {
        if (!QFileInfo::exists(staged) || QDir(staged).removeRecursively()) {
            QSqlQuery remove(m_db);
            remove.prepare("DELETE FROM workspace_documents WHERE id = ?");
            remove.addBindValue(id);
            remove.exec();
        }
        if (!copy->cancelled.load()) emit error(failure);
        return QString();
    };
    if (copy->cancelled.load() || !failure.isEmpty()) return abort();
    QSqlQuery prepare(m_db);
    prepare.prepare("UPDATE workspace_documents SET state = 'prepared', content_hash = ? WHERE id = ?");
    prepare.addBindValue(copy->hash);
    prepare.addBindValue(id);
    if (!prepare.exec() || !QDir().rename(staged, destination)) {
        failure = tr("Cannot publish the copied document; existing destinations are never overwritten.");
        return abort();
    }
    QSqlQuery ready(m_db);
    ready.prepare("UPDATE workspace_documents SET state = 'ready' WHERE id = ?");
    ready.addBindValue(id);
    if (!ready.exec()) {
        emit error(tr("The copy is saved; reopen the workspace to finish registering it."));
        return {};
    }
    recordDocumentStates(id, {copy->hash}, "ancestor");
    emit workspaceDocumentsChanged();
    return id;
}

// Reopen recovery: roll interrupted imports back, and replacements/deletions forward when their
// filesystem move completed or back when it did not. Never deletes published or trashed bytes.
bool DataStore::recoverDocumentImports() {
    QString staging, failure;
    if (!stagingDirectory(*m_workspace, staging, failure)) { emit error(failure); return false; }
    QSqlQuery pending(m_db);
    if (!pending.exec("SELECT id, name, state, content_hash, pending_hash, trash_entry FROM workspace_documents")) return false;
    QList<QStringList> rows;
    while (pending.next()) {
        QStringList row;
        for (int i = 0; i < 6; ++i) row.append(pending.value(i).toString());
        rows.append(row);
    }
    pending.finish();
    const auto trash = QDir(m_workspace->rootPath()).filePath(".zinc/trash");
    const auto update = [this](const QString& sql, const QVariantList& values) {
        QSqlQuery query(m_db);
        query.prepare(sql);
        for (const auto& value : values) query.addBindValue(value);
        return query.exec();
    };
    for (const auto& row : rows) {
        const auto& id = row[0];
        const auto& name = row[1];
        const auto& state = row[2];
        const auto& head = row[3];
        const auto& pendingHead = row[4];
        const auto& trashEntry = row[5];
        if (!canonicalUuid(id) || name.isEmpty() || name == "." || name == ".." || name.contains('/') || name.contains('\\')
            || (!trashEntry.isEmpty() && !canonicalUuid(trashEntry))) {
            emit error(tr("Invalid managed-document import record."));
            return false;
        }
        const auto staged = QDir(staging).filePath(id);
        const auto published = QDir(m_workspace->rootPath()).filePath("files/" + id);
        const auto trashed = trashEntry.isEmpty() ? QString() : QDir(trash).filePath(id + '/' + trashEntry);
        if (QFileInfo(staged).isSymLink() || QFileInfo(published).isSymLink() || QFileInfo(trash).isSymLink()
            || (!trashed.isEmpty() && QFileInfo(trashed).isSymLink())) {
            emit error(tr("Managed-document recovery refuses redirected import folders."));
            return false;
        }
        bool ok = true;
        if (state == "staging" || state == "prepared") {
            const bool finish = state == "prepared" && !QFileInfo::exists(staged)
                && QFileInfo::exists(QDir(published).filePath(name));
            if (!finish && QFileInfo::exists(staged) && !QDir(staged).removeRecursively()) {
                emit error(tr("Cannot clean an interrupted document copy; restore folder access and reopen."));
                return false;
            }
            ok = finish ? update("UPDATE workspace_documents SET state = 'ready' WHERE id = ?", {id})
                        : update("DELETE FROM workspace_documents WHERE id = ?", {id});
            if (ok && finish) recordDocumentStates(id, {head}, "ancestor");
        } else if (state == "replacing") {
            const bool priorDeleted = head.startsWith("deleted:");
            const auto prior = [&] {
                return priorDeleted ? update("UPDATE workspace_documents SET state = 'deleted', pending_hash = '' WHERE id = ?", {id})
                    : update("UPDATE workspace_documents SET state = 'ready', pending_hash = '', trash_entry = '' WHERE id = ?", {id});
            };
            const auto forward = [&] {
                const auto current = childName(published);
                return !current.isEmpty() && update("UPDATE workspace_documents SET state = 'ready', content_hash = ?, "
                    "pending_hash = '', trash_entry = '', name = ?, is_directory = ? WHERE id = ?",
                    {pendingHead, current, QFileInfo(QDir(published).filePath(current)).isDir(), id})
                    && recordDocumentStates(id, {pendingHead}, "ancestor");
            };
            if (exists(staged) && exists(published)) {
                ok = QDir(staged).removeRecursively() && prior();
            } else if (exists(staged)) {
                ok = QDir().rename(staged, published) && forward();
            } else if (exists(published)) {
                ok = forward();
            } else {
                ok = (priorDeleted || trashed.isEmpty() || !exists(trashed) || QDir().rename(trashed, published)) && prior();
            }
        } else if (state == "deleting") {
            ok = exists(published)
                ? update("UPDATE workspace_documents SET state = 'ready', pending_hash = '', trash_entry = '' WHERE id = ?", {id})
                : update("UPDATE workspace_documents SET state = 'deleted', content_hash = ?, pending_hash = '' WHERE id = ?", {pendingHead, id})
                    && recordDocumentStates(id, {pendingHead}, "ancestor");
        } else if (exists(staged)) {
            // An unregistered staged copy: incoming bytes can be resent; restored bytes return to trash.
            if (state == "deleted" && !trashed.isEmpty() && !exists(trashed))
                ok = QDir().mkpath(QFileInfo(trashed).absolutePath()) && QDir().rename(staged, trashed);
            else ok = QDir(staged).removeRecursively();
        }
        if (!ok) {
            emit error(tr("Cannot finish an interrupted managed-document change; restore folder access and reopen."));
            return false;
        }
    }
    return true;
}

QString DataStore::copyDocumentToWorkspace(const QUrl& source) {
    const auto copy = prepareDocumentCopy(source);
    if (!copy) return {};
    stageDocumentCopy(copy);
    return finishDocumentCopy(copy);
}

bool DataStore::documentMatches(const QString& documentId, const QString& name, const QString& expectedHash,
                                const QString& versionOf, const QString& versionHash) {
    if (documentImportBusy() || !m_workspace || !m_ready || !validHead(expectedHash)) return false;
    const auto head = currentDocumentHead(documentId);
    if (!head.isEmpty() && head == expectedHash) return true;
    if (documentStates(documentId).preserved.contains(expectedHash)) return true;
    if (!versionOf.isEmpty() && canonicalUuid(versionOf) && validHead(versionHash)
        && currentDocumentHead(versionOf) == versionHash) return true;
    // Preserved versions from before seen states were recorded: hash them under the original root name.
    const auto versionId = QUuid::createUuidV5(QUuid(documentId), expectedHash.toUtf8()).toString(QUuid::WithoutBraces);
    for (const auto& value : workspaceDocuments()) {
        const auto document = value.toMap();
        if (document.value("documentId").toString() != versionId) continue;
        return treeHashOf(workspaceFilePath(document.value("relativePath").toString()), name, kChunkedDocumentByteLimit) == expectedHash;
    }
    return false;
}

QJsonObject DataStore::documentPayloadObject(const QString& documentId, bool allowLarge, QString& failure) {
    const int byteLimit = allowLarge ? kChunkedDocumentByteLimit : documentByteLimit;
    if (documentImportBusy() || !m_workspace || !m_ready) return {};
    QSqlQuery row(m_db);
    row.prepare("SELECT name, is_directory, state, content_hash, version_of, version_hash FROM workspace_documents WHERE id = ?");
    row.addBindValue(documentId);
    if (!row.exec() || !row.next()) return {};
    const auto name = row.value(0).toString();
    const bool directory = row.value(1).toBool();
    const auto state = row.value(2).toString();
    const auto versionOf = row.value(4).toString();
    const auto versionHash = row.value(5).toString();
    row.finish();
    QJsonObject payload{{"documentId", documentId}, {"name", name}, {"directory", directory}};
    if (state == "deleted") {
        payload["deleted"] = true;
        payload["contentHash"] = currentDocumentHead(documentId);
        payload["entries"] = QJsonArray{};
    } else if (state == "ready") {
        const auto relative = documentId + '/' + name;
        const auto source = workspaceFilePath(relative);
        QJsonArray entries;
        QCryptographicHash hash(QCryptographicHash::Sha256);
        int byteCount = 0;
        if (source.isEmpty() || !collectDocument(source, name, entries, hash, byteCount, byteLimit)
            || workspaceFilePath(relative) != source) {
            failure = tr("Cannot send this copy. Transfers support readable local documents up to 256 KiB (8 MiB with chunk support) and 512 entries, without links or unsupported names. Retry after files stop changing.");
            return {};
        }
        QSet<QString> paths;
        for (const auto& value : entries) {
            const auto path = value.toObject().value("path").toString().toCaseFolded();
            if (paths.contains(path)) {
                failure = tr("Rename files whose names differ only by letter case before sending this folder.");
                return {};
            }
            paths.insert(path);
        }
        const auto head = QString::fromLatin1(hash.result().toHex());
        // The bytes captured for sending are this device's current head.
        recordDocumentStates(documentId, {head}, "ancestor");
        payload["contentHash"] = head;
        payload["entries"] = entries;
        if (!versionOf.isEmpty()) {
            payload["versionOf"] = versionOf;
            payload["versionHash"] = versionHash;
        }
    } else {
        return {};
    }
    if (const auto placement = documentPlacement(documentId); !placement.isEmpty()) payload["placement"] = placement;
    const auto states = documentStates(documentId);
    payload["ancestors"] = toJsonArray(states.ancestors);
    payload["preserved"] = toJsonArray(states.preserved);
    if (QJsonDocument(payload).toJson(QJsonDocument::Compact).size() > (allowLarge ? kChunkedDocumentPayloadLimit : documentPayloadLimit)) {
        failure = tr("Document paths exceed the initial transfer size limit.");
        return {};
    }
    return payload;
}

QByteArray DataStore::documentPayload(const QString& documentId, bool allowLarge) {
    QString failure;
    const auto payload = documentPayloadObject(documentId, allowLarge, failure);
    if (payload.isEmpty()) {
        if (!failure.isEmpty()) emit error(failure);
        return {};
    }
    return QJsonDocument(payload).toJson(QJsonDocument::Compact);
}

QString DataStore::applyIncomingDocument(const QByteArray& payload, const QString& session, bool allowLarge) {
    const int payloadLimit = allowLarge ? kChunkedDocumentPayloadLimit : documentPayloadLimit;
    if (session.isEmpty() || session != m_attachmentSessionId || !m_workspace || !m_ready
        || payload.isEmpty() || payload.size() > payloadLimit) return {};
    if (documentImportBusy()) {
        emit error(tr("Finish or cancel the current file operation, then ask the sending device to retry the copy."));
        return {};
    }
    const auto parsed = QJsonDocument::fromJson(payload);
    if (!parsed.isObject()) {
        emit error(tr("Document copy rejected: invalid or incomplete content. Existing copies were retained."));
        return {};
    }
    const auto object = parsed.object();
    const auto outcome = applyDocument(object, session, allowLarge, true);
    // Placement is independent of content: it applies whenever the document itself was accepted here.
    if (!outcome.isEmpty() && outcome != "version" && session == m_attachmentSessionId && object.value("placement").isObject())
        applyDocumentPlacement(object.value("documentId").toString(), object.value("placement").toObject());
    return outcome;
}

QString DataStore::applyDocument(const QJsonObject& object, const QString& session, bool allowLarge, bool versionDedupe) {
    const int byteLimit = allowLarge ? kChunkedDocumentByteLimit : documentByteLimit;
    const auto reject = [this] {
        emit error(tr("Document copy rejected: invalid or incomplete content, or an existing document would be replaced. Existing copies were retained."));
        return QString();
    };
    if (session != m_attachmentSessionId || !m_workspace || !m_ready) return {};
    const auto id = object.value("documentId").toString();
    const auto name = object.value("name").toString();
    const auto head = object.value("contentHash").toString();
    const auto entries = object.value("entries").toArray();
    const auto ancestors = parseHeads(object.value("ancestors"));
    const auto preserved = parseHeads(object.value("preserved"));
    const bool tombstone = object.value("deleted").toBool();
    const auto versionOf = object.value("versionOf").toString();
    const auto versionHash = object.value("versionHash").toString();
    const bool keepBoth = object.value("keepBoth").isBool() && object.value("keepBoth").toBool();
    if (!canonicalUuid(id) || !documentNameAllowed(name) || !object.value("directory").isBool()
        || !validHead(head) || tombstone != head.startsWith("deleted:")
        || (object.contains("deleted") && !object.value("deleted").isBool()) || !ancestors || !preserved
        || (object.contains("versionOf") && (!canonicalUuid(versionOf) || versionHash.size() != 64 || !validHead(versionHash)))
        || (tombstone ? !entries.isEmpty() : (entries.isEmpty() || entries.size() > documentEntryLimit))) return reject();
    QSet<QString> paths, directories;
    QList<QByteArray> decoded;
    int byteCount = 0;
    for (const auto& value : entries) {
        if (!value.isObject()) return reject();
        const auto entry = value.toObject();
        const auto path = entry.value("path").toString();
        const auto parts = path.split('/');
        if (path.size() > 1024 || parts.size() > 65 || parts[0] != name
            || !entry.value("directory").isBool() || paths.contains(path.toCaseFolded())) return reject();
        for (const auto& part : parts) if (!documentNameAllowed(part)) return reject();
        if (paths.isEmpty()) {
            if (path != name || entry.value("directory") != object.value("directory")) return reject();
        } else if (!directories.contains(path.left(path.lastIndexOf('/')))) return reject();
        paths.insert(path.toCaseFolded());
        QByteArray bytes;
        if (entry.value("directory").toBool()) {
            if (entry.contains("bytes")) return reject();
            directories.insert(path);
        } else {
            if (!entry.value("bytes").isString()) return reject();
            const auto result = QByteArray::fromBase64Encoding(entry.value("bytes").toString().toLatin1(),
                                                              QByteArray::AbortOnBase64DecodingErrors);
            if (!result) return reject();
            bytes = result.decoded;
            if (bytes.size() > byteLimit - byteCount) return reject();
            byteCount += int(bytes.size());
        }
        decoded.append(bytes);
    }
    if (!tombstone && entriesHash(entries, decoded) != head) return reject();

    QSqlQuery row(m_db);
    row.prepare("SELECT state FROM workspace_documents WHERE id = ?");
    row.addBindValue(id);
    if (!row.exec()) return reject();
    const bool known = row.next();
    const auto state = known ? row.value(0).toString() : QString();
    row.finish();
    if (known && state != "ready" && state != "deleted") return reject();
    const auto localHead = known ? currentDocumentHead(id) : QString();
    if (state == "ready" && !localHead.isEmpty()) recordDocumentStates(id, {localHead}, "ancestor");
    const auto merge = [&] {
        recordDocumentStates(id, *preserved, "preserved");
        recordDocumentStates(id, *ancestors, "ancestor");
        recordDocumentStates(id, {head}, "ancestor");
    };
    // Stage verified incoming bytes under staging/<id>/<name>.
    QString staging, failure;
    const auto stage = [&](const QString& staged) {
        if (!QDir().mkdir(staged)) return false;
        for (int i = 0; i < entries.size(); ++i) {
            const auto entry = entries[i].toObject();
            const auto path = QDir(staged).filePath(entry.value("path").toString());
            const QFileInfo parent(QFileInfo(path).absolutePath());
            if (parent.canonicalFilePath() != parent.absoluteFilePath() || QFileInfo(path).isSymLink()) return false;
            if (entry.value("directory").toBool()) {
                if (!QDir().mkdir(path)) return false;
            } else {
                QFile file(path);
                if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)
                    || file.write(decoded[i]) != decoded[i].size() || !file.flush()) return false;
            }
        }
        return treeHashOf(QDir(staged).filePath(name), name) == head && m_workspace->validate(failure)
            && !QFileInfo(staged).isSymLink();
    };
    const auto update = [&]() -> QString {
        if (tombstone) {
            if (state == "deleted") {
                QSqlQuery retarget(m_db);
                retarget.prepare("UPDATE workspace_documents SET content_hash = ? WHERE id = ?");
                retarget.addBindValue(head);
                retarget.addBindValue(id);
                if (!retarget.exec()) return reject();
            } else if (!moveDocumentToTrash(id, head)) return {};
            merge();
            emit workspaceDocumentsChanged();
            return "deleted";
        }
        if (!stagingDirectory(*m_workspace, staging, failure)) return reject();
        const auto staged = QDir(staging).filePath(id);
        if (exists(staged)) return reject();
        if (!stage(staged)) {
            QDir(staged).removeRecursively();
            return reject();
        }
        if (replaceDocument(id, name, head, state == "deleted").isEmpty()) return {};
        merge();
        return "updated";
    };

    if (known) {
        if (!localHead.isEmpty() && localHead == head) { merge(); return "current"; }
        if (!localHead.isEmpty() && ancestors->contains(localHead)) return update();
        const auto seen = documentStates(id);
        if (!localHead.isEmpty() && (seen.ancestors.contains(head) || seen.preserved.contains(head))) return "current";
        if (!localHead.isEmpty() && preserved->contains(localHead)) {
            // The sender keeps our content as a version; keep the same version here, then follow the sender.
            QString unused;
            const auto local = state == "ready" ? documentPayloadObject(id, true, unused) : QJsonObject{};
            if (state == "deleted" || (!local.isEmpty()
                    && !applyDocument(versionPayloadFrom(local), session, true, false).isEmpty()
                    && session == m_attachmentSessionId)) return update();
        }
        // Conflict: an edit beats a delete, and differing content is preserved beside the original.
        if (tombstone) { recordDocumentStates(id, {head}, "preserved"); return "kept"; }
        if (state == "deleted") return update();
        if (!keepBoth || !versionOf.isEmpty()) return reject();
        if (applyDocument(versionPayloadFrom(object), session, allowLarge, false).isEmpty()
            || session != m_attachmentSessionId) return {};
        recordDocumentStates(id, {head}, "preserved");
        return "version";
    }

    if (versionDedupe && !versionOf.isEmpty() && currentDocumentHead(versionOf) == versionHash) return "current";
    if (tombstone) {
        QSqlQuery insert(m_db);
        insert.prepare("INSERT INTO workspace_documents(id, name, is_directory, content_hash, state) VALUES(?, ?, ?, ?, 'deleted')");
        insert.addBindValue(id); insert.addBindValue(name); insert.addBindValue(object.value("directory").toBool());
        insert.addBindValue(head);
        if (!insert.exec()) return reject();
        merge();
        return "deleted";
    }
    if (!stagingDirectory(*m_workspace, staging, failure)) return reject();
    const auto destination = QDir(m_workspace->rootPath()).filePath("files/" + id);
    const auto direct = QDir(m_workspace->rootPath()).filePath("files/" + name);
    const auto staged = QDir(staging).filePath(id);
    if (exists(staged) || exists(destination) || exists(direct)) return reject();
    QSqlQuery insert(m_db);
    insert.prepare("INSERT INTO workspace_documents(id, name, is_directory, state, version_of, version_hash) VALUES(?, ?, ?, 'staging', ?, ?)");
    insert.addBindValue(id); insert.addBindValue(name); insert.addBindValue(object.value("directory").toBool());
    // Null QStrings bind as SQL NULL; these columns are NOT NULL.
    insert.addBindValue(versionOf.isEmpty() ? QString("") : versionOf);
    insert.addBindValue(versionOf.isEmpty() ? QString("") : versionHash);
    if (!insert.exec()) return reject();
    auto copy = std::make_shared<DocumentCopy>();
    copy->id = id; copy->name = name; copy->staged = staged; copy->destination = destination;
    if (!stage(staged)) copy->error = tr("Incoming document verification failed; existing copies were retained.");
    copy->hash = head;
    if (finishDocumentCopy(copy).isEmpty()) return {};
    merge();
    return "created";
}

// Publish staging/<id> as files/<id>. The previous bytes (if any) move to trash first; a database intent
// recorded before the moves lets reopen recovery complete or undo an interrupted replacement.
QString DataStore::replaceDocument(const QString& documentId, const QString& name, const QString& head, bool priorDeleted) {
    QString staging, failure;
    if (!stagingDirectory(*m_workspace, staging, failure)) { emit error(failure); return {}; }
    const auto staged = QDir(staging).filePath(documentId);
    const auto published = QDir(m_workspace->rootPath()).filePath("files/" + documentId);
    const auto trash = trashRoot();
    const auto entry = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto trashed = QDir(trash).filePath(documentId + '/' + entry);
    QSqlQuery intent(m_db);
    intent.prepare(priorDeleted
        ? "UPDATE workspace_documents SET state = 'replacing', pending_hash = ? WHERE id = ? AND state = 'deleted'"
        : "UPDATE workspace_documents SET state = 'replacing', pending_hash = ?, trash_entry = ? WHERE id = ? AND state = 'ready'");
    intent.addBindValue(head);
    if (!priorDeleted) intent.addBindValue(entry);
    intent.addBindValue(documentId);
    const auto undo = [&](const QString& message) {
        QSqlQuery restore(m_db);
        restore.prepare(priorDeleted ? "UPDATE workspace_documents SET state = 'deleted', pending_hash = '' WHERE id = ?"
                                     : "UPDATE workspace_documents SET state = 'ready', pending_hash = '', trash_entry = '' WHERE id = ?");
        restore.addBindValue(documentId);
        restore.exec();
        emit error(message);
        return QString();
    };
    if (trash.isEmpty() || !intent.exec() || intent.numRowsAffected() != 1) {
        emit error(tr("Cannot record the document update; existing copies were retained."));
        return {};
    }
    if (!priorDeleted && (!QDir().mkpath(QFileInfo(trashed).absolutePath()) || !QDir().rename(published, trashed)))
        return undo(tr("Cannot move the previous document version to workspace trash; existing copies were retained."));
    if (!QDir().rename(staged, published)) {
        if (!priorDeleted) QDir().rename(trashed, published);
        return undo(tr("Cannot publish the updated document; existing copies were retained."));
    }
    QSqlQuery ready(m_db);
    ready.prepare("UPDATE workspace_documents SET state = 'ready', content_hash = ?, pending_hash = '', trash_entry = '', "
                  "name = ?, is_directory = ? WHERE id = ?");
    ready.addBindValue(head);
    ready.addBindValue(name);
    ready.addBindValue(QFileInfo(QDir(published).filePath(name)).isDir());
    ready.addBindValue(documentId);
    if (!ready.exec()) {
        emit error(tr("The update is saved; reopen the workspace to finish registering it."));
        return {};
    }
    recordDocumentStates(documentId, {head}, "ancestor");
    emit workspaceDocumentsChanged();
    notifyFilePagesChanged(documentId);
    return "updated";
}

bool DataStore::moveDocumentToTrash(const QString& documentId, const QString& head) {
    const auto published = QDir(m_workspace->rootPath()).filePath("files/" + documentId);
    const bool hasBytes = exists(published);
    const auto trash = trashRoot();
    const auto entry = hasBytes ? QUuid::createUuid().toString(QUuid::WithoutBraces) : QString("");
    const auto trashed = QDir(trash).filePath(documentId + '/' + entry);
    QSqlQuery intent(m_db);
    intent.prepare("UPDATE workspace_documents SET state = 'deleting', pending_hash = ?, trash_entry = ? WHERE id = ? AND state = 'ready'");
    intent.addBindValue(head);
    intent.addBindValue(entry);
    intent.addBindValue(documentId);
    if (trash.isEmpty() || QFileInfo(published).isSymLink() || !intent.exec() || intent.numRowsAffected() != 1) {
        emit error(tr("Cannot move this document to workspace trash; nothing was changed."));
        return false;
    }
    if (hasBytes && (!QDir().mkpath(QFileInfo(trashed).absolutePath()) || !QDir().rename(published, trashed))) {
        QSqlQuery undo(m_db);
        undo.prepare("UPDATE workspace_documents SET state = 'ready', pending_hash = '', trash_entry = '' WHERE id = ?");
        undo.addBindValue(documentId);
        undo.exec();
        emit error(tr("Cannot move this document to workspace trash; nothing was changed."));
        return false;
    }
    QSqlQuery deleted(m_db);
    deleted.prepare("UPDATE workspace_documents SET state = 'deleted', content_hash = ?, pending_hash = '' WHERE id = ?");
    deleted.addBindValue(head);
    deleted.addBindValue(documentId);
    if (!deleted.exec()) {
        emit error(tr("The document is in workspace trash; reopen the workspace to finish deleting it."));
        return false;
    }
    recordDocumentStates(documentId, {head}, "ancestor");
    emit workspaceDocumentsChanged();
    notifyFilePagesChanged(documentId);
    return true;
}

bool DataStore::deleteWorkspaceDocument(const QString& documentId) {
    if (documentImportBusy() || !m_workspace || !m_ready || !canonicalUuid(documentId)) {
        emit error(tr("Open a workspace and finish or cancel the current file operation before deleting files."));
        return false;
    }
    QSqlQuery row(m_db);
    row.prepare("SELECT content_hash FROM workspace_documents WHERE id = ? AND state = 'ready'");
    row.addBindValue(documentId);
    if (!row.exec() || !row.next()) return false;
    const auto stored = row.value(0).toString();
    row.finish();
    const auto head = currentDocumentHead(documentId);
    // The tombstone must follow the deleted content so peers holding it apply the deletion.
    recordDocumentStates(documentId, {head.isEmpty() ? stored : head}, "ancestor");
    const auto tombstone = "deleted:" + QString::fromLatin1(QCryptographicHash::hash(
        QUuid::createUuid().toByteArray(), QCryptographicHash::Sha256).toHex());
    const auto moved = moveDocumentToTrash(documentId, tombstone);
    if (moved) emit localDocumentsChanged();
    return moved;
}

bool DataStore::restoreWorkspaceDocument(const QString& documentId) {
    if (documentImportBusy() || !m_workspace || !m_ready || !canonicalUuid(documentId)) {
        emit error(tr("Open a workspace and finish or cancel the current file operation before restoring files."));
        return false;
    }
    QSqlQuery row(m_db);
    row.prepare("SELECT trash_entry FROM workspace_documents WHERE id = ? AND state = 'deleted'");
    row.addBindValue(documentId);
    if (!row.exec() || !row.next()) return false;
    const auto entry = row.value(0).toString();
    row.finish();
    QString staging, failure;
    const auto trash = trashRoot();
    const auto trashed = QDir(trash).filePath(documentId + '/' + entry);
    const auto name = childName(trashed);
    if (!canonicalUuid(entry) || trash.isEmpty() || QFileInfo(trashed).isSymLink() || name.isEmpty()
        || !stagingDirectory(*m_workspace, staging, failure)) {
        emit error(tr("This document's trashed bytes are missing or redirected; nothing was restored."));
        return false;
    }
    const auto staged = QDir(staging).filePath(documentId);
    const auto head = treeHashOf(QDir(trashed).filePath(name), name);
    if (head.isEmpty() || exists(staged) || exists(QDir(m_workspace->rootPath()).filePath("files/" + documentId))
        || !QDir().rename(trashed, staged)) {
        emit error(tr("Cannot restore this document; its trashed bytes were left unchanged."));
        return false;
    }
    if (replaceDocument(documentId, name, head, true).isEmpty()) {
        // Keep restored bytes recoverable: return them to trash instead of discarding staging.
        if (exists(staged)) QDir().rename(staged, trashed);
        return false;
    }
    emit localDocumentsChanged();
    return true;
}

bool DataStore::documentRefreshBusy() const { return m_documentCopy && m_documentCopy->refresh; }

bool DataStore::startDocumentRefresh() {
    if (documentImportBusy() || !m_workspace || !m_ready) {
        emit error(tr("Open a workspace and finish or cancel the current file operation before checking files."));
        return false;
    }
    auto copy = std::make_shared<DocumentCopy>();
    copy->refresh = true;
    copy->root = m_workspace->rootPath();
    copy->documents = workspaceDocuments();
    for (auto& value : copy->documents) {
        auto document = value.toMap();
        document.insert("source", workspaceFilePath(document.value("relativePath").toString()));
        value = document;
    }
    startDocumentWorker(copy);
    return true;
}

void DataStore::hashDocuments(const std::shared_ptr<DocumentCopy>& copy) {
    const auto safePath = [&](const QString& source) {
        if (!source.startsWith(copy->root + "/files/")) return false;
        auto path = copy->root;
        if (QFileInfo(path).isSymLink()) return false;
        for (const auto& part : source.mid(copy->root.size() + 1).split('/')) {
            if (part.isEmpty() || part == "." || part == "..") return false;
            path = QDir(path).filePath(part);
            if (QFileInfo(path).isSymLink()) return false;
        }
        return true;
    };
    for (const auto& value : copy->documents) {
        if (copy->cancelled.load()) return;
        const auto document = value.toMap();
        const auto source = document.value("source").toString();
        QCryptographicHash hash(QCryptographicHash::Sha256);
        TreeWalk walk;
        if (!safePath(source)
            || !processDocumentEntry(source, {}, document.value("name").toString(), hash, copy->error, copy->cancelled, walk)
            || !safePath(source)) {
            if (copy->error.isEmpty()) copy->error = tr("Cannot check a missing or redirected workspace file.");
            return;
        }
        copy->hashes.insert(document.value("documentId").toString(), QString::fromLatin1(hash.result().toHex()));
    }
}

int DataStore::finishDocumentRefresh(const std::shared_ptr<DocumentCopy>& copy) {
    if (copy->cancelled.load() || copy->session != m_attachmentSessionId) return -1;
    if (!copy->error.isEmpty()) { emit error(copy->error); return -1; }
    if (!m_db.transaction()) { emit error(tr("Cannot save file checks; retry.")); return -1; }
    int changed = 0;
    QStringList changedIds;
    for (const auto& value : copy->documents) {
        const auto document = value.toMap();
        const auto id = document.value("documentId").toString();
        const auto hash = copy->hashes.value(id).toString();
        const auto path = workspaceFilePath(document.value("relativePath").toString());
        if (path.isEmpty() || !QFileInfo(path).exists() || !QFileInfo(path).isReadable() || hash.isEmpty()) {
            m_db.rollback();
            emit error(tr("A workspace file was redirected during checking; retry."));
            return -1;
        }
        if (hash == document.value("contentHash").toString()) continue;
        QSqlQuery update(m_db);
        update.prepare("UPDATE workspace_documents SET content_hash = ? WHERE id = ? AND state = 'ready' AND content_hash = ?");
        update.addBindValue(hash);
        update.addBindValue(id);
        update.addBindValue(document.value("contentHash"));
        if (!update.exec() || update.numRowsAffected() != 1 || !recordDocumentStates(id, {hash}, "ancestor")) {
            m_db.rollback();
            emit error(tr("Cannot save file checks; no hashes were changed. Retry."));
            return -1;
        }
        ++changed;
        changedIds.append(id);
    }
    if (!m_db.commit()) {
        m_db.rollback();
        emit error(tr("Cannot save file checks; no hashes were changed. Retry."));
        return -1;
    }
    emit workspaceDocumentsChanged();
    // Refresh found edits made outside Zinc; open editors reload them.
    for (const auto& id : changedIds) notifyFilePagesChanged(id);
    return changed;
}

bool DataStore::startDocumentImport(const QUrl& source) {
    const auto copy = prepareDocumentCopy(source);
    if (!copy) return false;
    startDocumentWorker(copy);
    return true;
}

void DataStore::startDocumentWorker(const std::shared_ptr<DocumentCopy>& copy) {
    m_documentCopy = copy;
    copy->session = m_attachmentSessionId;
    copy->thread = QThread::create([copy] {
        if (copy->refresh) hashDocuments(copy);
        else stageDocumentCopy(copy);
    });
    connect(copy->thread, &QThread::finished, this, [this, copy] {
        if (m_documentCopy != copy) return;
        const auto changed = copy->refresh ? finishDocumentRefresh(copy) : -1;
        const auto id = copy->refresh ? QString() : finishDocumentCopy(copy);
        m_documentCopy.reset();
        copy->thread->deleteLater();
        emit documentImportBusyChanged();
        if (copy->session != m_attachmentSessionId) return;
        if (copy->refresh) emit documentRefreshFinished(changed >= 0, qMax(0, changed));
        else emit documentImportFinished(id);
        if (changed > 0 || !id.isEmpty()) emit localDocumentsChanged();
    });
    emit documentImportBusyChanged();
    copy->thread->start();
}

void DataStore::cancelDocumentImport() {
    if (m_documentCopy) m_documentCopy->cancelled.store(true);
}

void DataStore::stopDocumentImport() {
    if (!m_documentCopy) return;
    const auto copy = m_documentCopy;
    copy->cancelled.store(true);
    disconnect(copy->thread, nullptr, this, nullptr);
    copy->thread->wait();
    if (!copy->refresh) finishDocumentCopy(copy);
    delete copy->thread;
    m_documentCopy.reset();
}

QString DataStore::workspaceFilePath(const QString& relativePath) const {
    if (!m_workspace || !m_ready || relativePath.isEmpty() || QDir::isAbsolutePath(relativePath)
        || relativePath.contains('\\')) return {};
    const auto parts = relativePath.split('/');
    if (parts.size() < 2) return {};
    QSqlQuery document(m_db);
    document.prepare("SELECT name FROM workspace_documents WHERE id = ? AND state = 'ready'");
    document.addBindValue(parts[0]);
    if (!document.exec() || !document.next() || document.value(0).toString() != parts[1]) return {};
    QString failure;
    if (!m_workspace->validate(failure)) return {};
    auto path = QDir(m_workspace->rootPath()).filePath("files");
    for (const auto& part : parts) {
        if (part.isEmpty() || part == "." || part == "..") return {};
        path = QDir(path).filePath(part);
        if (QFileInfo(path).isSymLink()) return {};
    }
    return path;
}

QVariantList DataStore::workspaceFileEntries(const QString& relativePath) const {
    QVariantList entries;
    if (relativePath.isEmpty()) {
        for (const auto& value : workspaceDocuments()) {
            auto entry = value.toMap();
            const auto path = workspaceFilePath(entry.value("relativePath").toString());
            entry.insert("available", !path.isEmpty() && QFileInfo(path).exists() && QFileInfo(path).isReadable());
            entries.append(entry);
        }
        return entries;
    }
    const auto path = workspaceFilePath(relativePath);
    if (path.isEmpty() || !QFileInfo(path).isDir()) return entries;
    for (const auto& info : QDir(path).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::DirsFirst | QDir::Name)) {
        entries.append(QVariantMap{{"name", info.fileName()}, {"relativePath", relativePath + '/' + info.fileName()},
            {"isDirectory", info.isDir()}, {"available", !info.isSymLink() && info.isReadable()}});
    }
    return entries;
}

bool DataStore::openWorkspaceFile(const QString& relativePath) {
    const auto path = workspaceFilePath(relativePath);
    if (path.isEmpty() || !QFileInfo(path).isFile() || !QFileInfo(path).isReadable()
        || !DataStore::openExternalUrl(QUrl::fromLocalFile(path))) {
        emit error(tr("Cannot open this workspace file; it may be missing, redirected, or unsupported by the platform."));
        return false;
    }
    return true;
}

namespace {
QString linkMetadataPath(const WorkspaceDirectory& workspace, const QString& id) {
    if (QUuid(id).isNull() || QUuid(id).toString(QUuid::WithoutBraces) != id) return {};
    return QDir(workspace.rootPath()).filePath(".zinc/local/link-" + id + ".json");
}
QJsonObject readLink(const WorkspaceDirectory& workspace, const QString& id) {
    const auto path = linkMetadataPath(workspace, id);
    QFile file(path);
    if (path.isEmpty() || QFileInfo(path).isSymLink() || !file.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}
bool writeLink(const WorkspaceDirectory& workspace, const QString& id, const QJsonObject& record) {
    const auto path = linkMetadataPath(workspace, id);
    if (path.isEmpty() || QFileInfo(path).isSymLink()) return false;
    const auto bytes = QJsonDocument(record).toJson();
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}
}

QString DataStore::localLinkCapabilityError() const {
#if defined(Q_OS_WIN) || defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return tr("Native symbolic links are not supported by Zinc on this platform yet.");
#else
    if (!m_workspace || !m_ready) return tr("Open a workspace before adding a symbolic link.");
    QString failure;
    if (!m_workspace->validate(failure)) return failure;
    const auto probe = QDir(m_workspace->rootPath()).filePath("links/.probe-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    if (!QFile::link(m_workspace->rootPath(), probe)) return tr("This workspace does not permit native symbolic links.");
    const bool native = QFileInfo(probe).isSymLink();
    if (!QFile::remove(probe)) return tr("Cannot remove the symbolic-link capability probe.");
    return native ? QString() : tr("This filesystem does not create native symbolic links.");
#endif
}

QString DataStore::createLocalLink(const QUrl& source) {
    const auto capability = localLinkCapabilityError();
    if (!capability.isEmpty()) { emit error(capability); return {}; }
    const QFileInfo target(source.toLocalFile());
    const auto path = target.canonicalFilePath();
    const auto root = m_workspace->rootPath();
    if (!source.isLocalFile() || path.isEmpty() || target.isSymLink()
        || (!target.isFile() && !target.isDir()) || path == root
        || path.startsWith(root + '/') || root.startsWith(path + '/')) {
        emit error(tr("Select an existing file or folder outside the workspace, without recursive links."));
        return {};
    }
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto link = QDir(root).filePath("links/" + id);
    QJsonObject record{{"state", "prepared"}, {"name", target.fileName()}, {"target", path},
        {"isDirectory", target.isDir()}};
    if (!writeLink(*m_workspace, id, record)) {
        emit error(tr("Cannot save local symbolic-link metadata."));
        return {};
    }
    qInfo("DataStore: Local link metadata prepared");
    if (!QFile::link(path, link) || !QFileInfo(link).isSymLink()) {
        if (!QFileInfo(link).exists() && !QFileInfo(link).isSymLink())
            QFile::remove(linkMetadataPath(*m_workspace, id));
        emit localLinksChanged();
        emit error(tr("Cannot create a native symbolic link in this workspace."));
        return {};
    }
    qInfo("DataStore: Local link created");
    record.insert("state", "ready");
    if (!writeLink(*m_workspace, id, record)) {
        emit localLinksChanged();
        emit error(tr("The local link is saved; reopen the workspace to finish registering it."));
        return {};
    }
    qInfo("DataStore: Local link registration committed");
    emit localLinksChanged();
    return id;
}

void DataStore::recoverLocalLinks() {
    QString failure;
    if (!m_workspace->validate(failure)) { emit error(failure); return; }
    const QDir local(QDir(m_workspace->rootPath()).filePath(".zinc/local"));
    for (const auto& name : local.entryList({"link-*.json"}, QDir::Files, QDir::Name)) {
        const auto id = name.mid(5, name.size() - 10);
        auto record = readLink(*m_workspace, id);
        if (record.value("state").toString() != "prepared") continue;
        const auto target = record.value("target").toString();
        const auto displayName = record.value("name").toString();
        if (!QDir::isAbsolutePath(target) || displayName.isEmpty() || displayName == "." || displayName == ".."
            || displayName.contains('/') || displayName.contains('\\') || !record.value("isDirectory").isBool()) {
            emit error(tr("Invalid pending local-link metadata; no files were changed."));
            continue;
        }
        const QFileInfo link(QDir(m_workspace->rootPath()).filePath("links/" + id));
        if (!link.exists() && !link.isSymLink()) {
            if (!QFile::remove(linkMetadataPath(*m_workspace, id)))
                emit error(tr("Cannot discard an interrupted local-link registration; restore folder access and reopen."));
        } else if (link.isSymLink() && link.symLinkTarget() == target) {
            record.insert("state", "ready");
            if (!writeLink(*m_workspace, id, record))
                emit error(tr("Cannot finish local-link registration; restore folder access and reopen."));
        } else {
            emit error(tr("An interrupted local link was replaced or redirected; no files were changed."));
        }
    }
}

QVariantList DataStore::localLinks() const {
    QVariantList entries;
    if (!m_workspace || !m_ready) return entries;
    QString failure;
    if (!m_workspace->validate(failure)) return entries;
    const QDir local(QDir(m_workspace->rootPath()).filePath(".zinc/local"));
    for (const auto& name : local.entryList({"link-*.json"}, QDir::Files, QDir::Name)) {
        const auto id = name.mid(5, name.size() - 10);
        const auto record = readLink(*m_workspace, id);
        if (record.isEmpty()) continue;
        const QFileInfo link(QDir(m_workspace->rootPath()).filePath("links/" + id));
        auto entry = record.toVariantMap();
        entry.insert("linkId", id);
        entry.insert("available", record.value("state").toString() != "prepared"
            && link.isSymLink() && link.symLinkTarget() == record.value("target").toString()
            && link.exists() && link.isReadable());
        entries.append(entry);
    }
    return entries;
}

bool DataStore::openLocalLink(const QString& id) {
    for (const auto& value : localLinks()) {
        const auto entry = value.toMap();
        if (entry.value("linkId").toString() == id && entry.value("available").toBool())
            return DataStore::openExternalUrl(QUrl::fromLocalFile(entry.value("target").toString()));
    }
    emit error(tr("This local link is missing, inaccessible, or has been redirected."));
    return false;
}

bool DataStore::removeLocalLink(const QString& id) {
    if (!m_workspace || !m_ready) return false;
    QString failure;
    if (!m_workspace->validate(failure) || readLink(*m_workspace, id).isEmpty()) return false;
    const auto path = QDir(m_workspace->rootPath()).filePath("links/" + id);
    const QFileInfo link(path);
    if ((link.exists() || link.isSymLink()) && (!link.isSymLink() || !QFile::remove(path))) {
        emit error(tr("Cannot remove this local link; the target was left unchanged."));
        return false;
    }
    if (!QFile::remove(linkMetadataPath(*m_workspace, id))) return false;
    emit localLinksChanged();
    return true;
}
// ---- File pages -------------------------------------------------------------------------------
namespace {
bool markdownName(const QString& name) {
    const auto suffix = QFileInfo(name).suffix().toLower();
    return suffix == "md" || suffix == "markdown";
}

struct FilePageRef {
    QString kind;   // "doc" or "link"
    QString id;     // document or link UUID
    QString inner;  // path inside a copied folder; empty for a copied file or a link
};

std::optional<FilePageRef> parseFilePageId(const QString& pageId) {
    const auto colon = pageId.indexOf(':');
    if (colon < 0) return std::nullopt;
    FilePageRef ref{pageId.left(colon), pageId.mid(colon + 1, 36), {}};
    const auto rest = pageId.mid(colon + 1 + 36);
    if ((ref.kind != "doc" && ref.kind != "link") || !canonicalUuid(ref.id)) return std::nullopt;
    if (!rest.isEmpty()) {
        if (ref.kind != "doc" || !rest.startsWith('/')) return std::nullopt;
        ref.inner = rest.mid(1);
        for (const auto& part : ref.inner.split('/'))
            if (part.isEmpty() || part == "." || part == ".." || part.contains('\\')) return std::nullopt;
    }
    return ref;
}

// Null QStrings bind as SQL NULL; placement columns are NOT NULL.
QString nonNull(const QString& value) { return value.isNull() ? QString("") : value; }

bool placementIdAllowed(const QString& id) {
    static const QRegularExpression pattern("^[A-Za-z0-9_-]{1,128}$");
    return id.isEmpty() || pattern.match(id).hasMatch();
}

QByteArray sha256(const QByteArray& bytes) {
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}

// Editors work on LF text without a byte-order mark; writes restore the file's own conventions.
struct DecodedText { QString text; bool bom = false; bool crlf = false; bool valid = false; };

DecodedText decodeFileText(const QByteArray& bytes) {
    DecodedText decoded;
    auto decoder = QStringDecoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    QString text = decoder(bytes);
    if (decoder.hasError()) return decoded;
    decoded.bom = text.startsWith(QChar(0xFEFF));
    if (decoded.bom) text.remove(0, 1);
    decoded.crlf = text.contains("\r\n");
    if (decoded.crlf) text.replace("\r\n", "\n");
    decoded.text = text;
    decoded.valid = true;
    return decoded;
}

QByteArray encodeFileText(QString text, const DecodedText& like) {
    if (like.crlf) text.replace("\n", "\r\n");
    if (like.bom) text.prepend(QChar(0xFEFF));
    return text.toUtf8();
}
} // namespace

bool DataStore::isFilePageId(const QString& pageId) const {
    return parseFilePageId(pageId).has_value();
}

QString DataStore::filePageIdForEntry(const QVariantMap& entry) const {
    if (entry.value("isDirectory").toBool() || !markdownName(entry.value("name").toString())) return {};
    const auto linkId = entry.value("linkId").toString();
    if (!linkId.isEmpty()) return canonicalUuid(linkId) ? "link:" + linkId : QString();
    // relativePath is "<documentId>/<root name>[/<inner path>]".
    const auto parts = entry.value("relativePath").toString().split('/');
    if (parts.size() < 2 || !canonicalUuid(parts[0])) return {};
    const auto inner = parts.mid(2).join('/');
    return "doc:" + parts[0] + (inner.isEmpty() ? QString() : "/" + inner);
}

QString DataStore::filePagePath(const QString& pageId) const {
    const auto ref = parseFilePageId(pageId);
    if (!ref || !m_workspace || !m_ready) return {};
    if (ref->kind == "link") {
        for (const auto& value : localLinks()) {
            const auto link = value.toMap();
            if (link.value("linkId").toString() != ref->id || !link.value("available").toBool()) continue;
            const QFileInfo target(link.value("target").toString());
            if (!target.isFile() || !markdownName(target.fileName())) return {};
            // Write through to the original file, never replacing the link itself.
            return target.canonicalFilePath();
        }
        return {};
    }
    QSqlQuery row(m_db);
    row.prepare("SELECT name, is_directory FROM workspace_documents WHERE id = ? AND state = 'ready'");
    row.addBindValue(ref->id);
    if (!row.exec() || !row.next() || row.value(1).toBool() != !ref->inner.isEmpty()) return {};
    const auto name = row.value(0).toString();
    const auto path = workspaceFilePath(ref->id + '/' + name + (ref->inner.isEmpty() ? QString() : '/' + ref->inner));
    const QFileInfo info(path);
    return !path.isEmpty() && info.isFile() && markdownName(info.fileName()) ? path : QString();
}

QJsonObject DataStore::documentPlacement(const QString& documentId) const {
    QSqlQuery row(m_db);
    row.prepare("SELECT placement_notebook_id, placement_parent_id, placement_sort_order, placement_updated_at "
                "FROM workspace_documents WHERE id = ?");
    row.addBindValue(documentId);
    if (!row.exec() || !row.next() || row.value(3).toString().isEmpty()) return {};
    return QJsonObject{{"notebookId", row.value(0).toString()}, {"parentId", row.value(1).toString()},
        {"sortOrder", row.value(2).toInt()}, {"updatedAt", row.value(3).toString()}};
}

QVariantMap DataStore::filePage(const QString& pageId) const {
    const auto path = filePagePath(pageId);
    if (path.isEmpty()) return {};
    const auto ref = parseFilePageId(pageId);
    const QFileInfo info(path);
    QVariantMap page{{"pageId", pageId}, {"title", info.completeBaseName()}, {"fileName", info.fileName()},
        {"icon", QStringLiteral("📝")}, {"notebookId", QString()}, {"parentId", QString()}, {"depth", 0},
        {"sortOrder", 0}, {"isFilePage", true}, {"isLinkedFile", ref->kind == "link"},
        {"isReadOnly", !info.isWritable()}, {"updatedAt", info.lastModified().toUTC().toString(Qt::ISODateWithMs)},
        {"createdAt", QString()}};
    if (ref->kind == "doc" && ref->inner.isEmpty()) {
        const auto placement = documentPlacement(ref->id);
        const auto notebookId = placement.value("notebookId").toString();
        const auto parentId = placement.value("parentId").toString();
        // A placement whose notebook or parent page is not (yet) here leaves the file under Files.
        const auto parent = parentId.isEmpty() ? QVariantMap{} : const_cast<DataStore*>(this)->getPage(parentId);
        const bool resolved = parentId.isEmpty()
            ? !notebookId.isEmpty() && !const_cast<DataStore*>(this)->getNotebook(notebookId).isEmpty()
            : !parent.isEmpty() && !parent.value("isIncomingSharedPage").toBool();
        if (resolved) {
            page["notebookId"] = parentId.isEmpty() ? notebookId : parent.value("notebookId").toString();
            page["parentId"] = parentId;
            page["depth"] = parentId.isEmpty() ? 0 : parent.value("depth").toInt() + 1;
            page["sortOrder"] = placement.value("sortOrder").toInt();
            page["isPlaced"] = true;
        }
    }
    return page;
}

QVariantList DataStore::filePages() const {
    QVariantList pages;
    for (const auto& value : workspaceDocuments()) {
        const auto document = value.toMap();
        if (document.value("isDirectory").toBool() || !markdownName(document.value("name").toString())) continue;
        const auto page = filePage("doc:" + document.value("documentId").toString());
        if (page.value("isPlaced").toBool()) pages.append(page);
    }
    return pages;
}

bool DataStore::setFilePagePlacement(const QString& pageId, const QString& notebookId,
                                     const QString& parentId, int sortOrder) {
    const auto ref = parseFilePageId(pageId);
    if (!ref || ref->kind != "doc" || !ref->inner.isEmpty() || filePagePath(pageId).isEmpty()
        || !placementIdAllowed(notebookId) || !placementIdAllowed(parentId)) {
        emit error(tr("Only copied Markdown files can be placed in the page tree."));
        return false;
    }
    if (!parentId.isEmpty() && getPage(parentId).isEmpty()) return false;
    if (parentId.isEmpty() && !notebookId.isEmpty() && getNotebook(notebookId).isEmpty()) return false;
    const auto current = documentPlacement(ref->id);
    if (!current.isEmpty() && current.value("notebookId").toString() == notebookId
        && current.value("parentId").toString() == parentId && current.value("sortOrder").toInt() == sortOrder) return true;
    // Strictly newer than the stored placement, so a local move always wins over what this device last saw.
    auto updatedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    if (updatedAt <= current.value("updatedAt").toString())
        updatedAt = QDateTime::fromString(current.value("updatedAt").toString(), Qt::ISODateWithMs)
            .addMSecs(1).toUTC().toString(Qt::ISODateWithMs);
    QSqlQuery update(m_db);
    update.prepare("UPDATE workspace_documents SET placement_notebook_id = ?, placement_parent_id = ?, "
                   "placement_sort_order = ?, placement_updated_at = ? WHERE id = ? AND state = 'ready'");
    update.addBindValue(nonNull(notebookId));
    update.addBindValue(nonNull(parentId));
    update.addBindValue(sortOrder);
    update.addBindValue(updatedAt);
    update.addBindValue(ref->id);
    if (!update.exec() || update.numRowsAffected() != 1) {
        emit error(tr("Cannot save this file's place in the page tree."));
        return false;
    }
    emit pagesChanged();
    emit workspaceDocumentsChanged();
    emit localDocumentsChanged();
    return true;
}

bool DataStore::applyDocumentPlacement(const QString& documentId, const QJsonObject& placement) {
    if (!m_ready || placement.isEmpty() || !canonicalUuid(documentId)) return false;
    const auto notebookId = placement.value("notebookId").toString();
    const auto parentId = placement.value("parentId").toString();
    const auto updatedAt = placement.value("updatedAt").toString();
    if (!placementIdAllowed(notebookId) || !placementIdAllowed(parentId) || !placement.value("sortOrder").isDouble()
        || !QDateTime::fromString(updatedAt, Qt::ISODateWithMs).isValid()) return false;
    const auto current = documentPlacement(documentId);
    const auto key = [](const QJsonObject& p) {
        return p.value("updatedAt").toString() + '\x1f' + QJsonDocument(p).toJson(QJsonDocument::Compact);
    };
    if (!current.isEmpty() && key(placement) <= key(current)) return false;
    QSqlQuery update(m_db);
    update.prepare("UPDATE workspace_documents SET placement_notebook_id = ?, placement_parent_id = ?, "
                   "placement_sort_order = ?, placement_updated_at = ? WHERE id = ? AND state IN ('ready', 'deleted')");
    update.addBindValue(nonNull(notebookId));
    update.addBindValue(nonNull(parentId));
    update.addBindValue(placement.value("sortOrder").toInt());
    update.addBindValue(updatedAt);
    update.addBindValue(documentId);
    if (!update.exec() || update.numRowsAffected() != 1) return false;
    emit pagesChanged();
    emit workspaceDocumentsChanged();
    return true;
}

QString DataStore::readFilePage(const QString& pageId) {
    const auto path = filePagePath(pageId);
    QFile file(path);
    if (path.isEmpty() || QFileInfo(path).size() > kChunkedDocumentByteLimit || !file.open(QIODevice::ReadOnly)) return {};
    const auto bytes = file.readAll();
    const auto decoded = decodeFileText(bytes);
    if (!decoded.valid) return {};
    const auto hash = sha256(bytes);
    auto& state = m_filePages[pageId];
    // Unchanged bytes since the last save: hand the editor back exactly what it saved.
    if (state.hash != hash) state = {hash, decoded.text};
    return state.editorText;
}

bool DataStore::backupExternalFileEdit(const QString& pageId, const QString& path, const QByteArray& bytes) {
    const auto trash = trashRoot();
    if (trash.isEmpty()) return false;
    const auto folder = QDir(trash).filePath("external-edits/" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    QSaveFile backup(QDir(folder).filePath(QFileInfo(path).fileName()));
    const bool saved = QDir().mkpath(folder) && backup.open(QIODevice::WriteOnly)
        && backup.write(bytes) == bytes.size() && backup.commit();
    if (saved) qInfo() << "DataStore: kept the external edit of" << pageId << "in" << folder;
    return saved;
}

bool DataStore::saveFilePage(const QString& pageId, const QString& markdown) {
    const auto path = filePagePath(pageId);
    QFile current(path);
    if (path.isEmpty() || QFileInfo(path).size() > kChunkedDocumentByteLimit || !current.open(QIODevice::ReadOnly)) {
        emit error(tr("Cannot save this file: it is missing, redirected, too large, or no longer Markdown."));
        return false;
    }
    const auto bytes = current.readAll();
    current.close();
    const auto decoded = decodeFileText(bytes);
    if (!decoded.valid) {
        emit error(tr("Cannot save this file: it is not UTF-8 text."));
        return false;
    }
    const auto state = m_filePages.value(pageId);
    const auto hash = sha256(bytes);
    if (state.hash == hash && state.editorText == markdown) return true;
    // Changed outside Zinc since the editor loaded it: keep that version recoverable before writing ours.
    if (!state.hash.isEmpty() && state.hash != hash && !backupExternalFileEdit(pageId, path, bytes)) {
        emit error(tr("This file changed outside Zinc and its version could not be kept; nothing was saved."));
        return false;
    }
    const auto ref = parseFilePageId(pageId);
    const auto previousHead = ref->kind == "doc" ? currentDocumentHead(ref->id) : QString();
    const auto merged = MarkdownBlocks().mergePreservingSource(decoded.text, markdown);
    const auto output = encodeFileText(merged, decoded);
    if (output != bytes) {
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(output) != output.size() || !file.commit()) {
            emit error(tr("Cannot save this file: %1").arg(file.errorString()));
            return false;
        }
    }
    m_filePages[pageId] = {sha256(output), markdown};
    if (ref->kind == "doc" && output != bytes) {
        // The edited bytes are this device's new head; automatic file sync sends them.
        const auto head = currentDocumentHead(ref->id);
        QSqlQuery update(m_db);
        update.prepare("UPDATE workspace_documents SET content_hash = ? WHERE id = ? AND state = 'ready'");
        update.addBindValue(head);
        update.addBindValue(ref->id);
        if (!head.isEmpty() && update.exec()) {
            recordDocumentStates(ref->id, {head, previousHead}, "ancestor");
            emit localDocumentsChanged();
        }
    }
    emit pageContentChanged(pageId);
    return true;
}

void DataStore::notifyFilePagesChanged(const QString& documentId) {
    const auto prefix = "doc:" + documentId;
    const auto ids = m_filePages.keys();
    for (const auto& id : ids)
        if (id == prefix || id.startsWith(prefix + '/')) emit pageContentChanged(id);
}

QVariantList DataStore::placeFilePages(const QVariantList& pages) {
    QVariantList notes;
    for (const auto& value : pages) {
        const auto page = value.toMap();
        const auto id = page.value("pageId").toString();
        if (isFilePageId(page.value("parentId").toString())) {
            // Keep the note where it is stored; saveAllPages() deletes pages missing from its list.
            const auto stored = getPage(id);
            if (!stored.isEmpty()) notes.append(stored);
            continue;
        }
        if (!isFilePageId(id)) { notes.append(value); continue; }
        const auto current = filePage(id);
        const auto parentId = page.value("parentId").toString();
        const auto notebookId = parentId.isEmpty() ? page.value("notebookId").toString() : QString();
        if (current.isEmpty() || (current.value("isPlaced").toBool() && current.value("parentId") == parentId
                && (!parentId.isEmpty() || current.value("notebookId") == notebookId)
                && current.value("sortOrder") == page.value("sortOrder"))) continue;
        setFilePagePlacement(id, notebookId, parentId, page.value("sortOrder").toInt());
    }
    return notes;
}

namespace {
DataStore::ExternalUrlOpener& externalUrlOpenerStorage() {
    static DataStore::ExternalUrlOpener opener;
    return opener;
}
} // namespace

void DataStore::setExternalUrlOpener(ExternalUrlOpener opener) {
    externalUrlOpenerStorage() = std::move(opener);
}

bool DataStore::openExternalUrl(const QUrl& url) {
    const auto& opener = externalUrlOpenerStorage();
    return opener ? opener(url) : false;
}

bool DataStore::openFileReference(const QString& reference) {
    const auto ref = parseFilePageId(reference);
    if (!ref || !m_workspace || !m_ready) return false;
    if (ref->kind == "link") return openLocalLink(ref->id);
    QSqlQuery row(m_db);
    row.prepare("SELECT name FROM workspace_documents WHERE id = ? AND state = 'ready'");
    row.addBindValue(ref->id);
    const auto path = row.exec() && row.next()
        ? workspaceFilePath(ref->id + '/' + row.value(0).toString() + (ref->inner.isEmpty() ? QString() : '/' + ref->inner))
        : QString();
    if (path.isEmpty() || !QFileInfo::exists(path) || !DataStore::openExternalUrl(QUrl::fromLocalFile(path))) {
        emit error(tr("This workspace file is missing on this device or cannot be opened."));
        return false;
    }
    return true;
}

bool DataStore::openFilePageExternally(const QString& pageId) {
    const auto path = filePagePath(pageId);
    if (path.isEmpty() || !DataStore::openExternalUrl(QUrl::fromLocalFile(path))) {
        emit error(tr("Cannot open this file in its default application."));
        return false;
    }
    return true;
}
} // namespace zinc::ui
