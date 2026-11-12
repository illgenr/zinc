#include "ui/DataStore.hpp"

#include <QDebug>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>

#include <algorithm>

// Page trash (docs/page-trash-spec.md). A trashed page's row moves from `pages` to
// `trashed_pages`, so every query on `pages` (tree, search, links, exports, sync, history
// capture) leaves it out without a filter. Pages trashed together share `trash_root_id`, the
// topmost of them, and are listed, restored and purged as one item. Its history stays in the
// page_history_* tables until the item is purged.

namespace zinc::ui {
namespace {

// Every column of `pages`; `trashed_pages` has the same ones plus trash_root_id and trashed_at.
const QString kPageColumns = QStringLiteral(
    "id, notebook_id, title, icon, parent_id, content_markdown, full_width, depth, sort_order, "
    "last_synced_at, last_synced_title, last_synced_content_markdown, created_by, last_updated_by, "
    "created_at, updated_at");

// Must match the restore margin used by applyDeletedPageUpdates (kDeleteConflictSkewToleranceMs):
// a restore has to beat its own deletion records by more than that to stay restored.
constexpr qint64 kRestoreAfterDeletionMs = 1001;

QString timestamp(const QDateTime& time) { return time.toUTC().toString("yyyy-MM-dd HH:mm:ss.zzz"); }

QDateTime parse(const QString& text) {
    auto time = QDateTime::fromString(text, "yyyy-MM-dd HH:mm:ss.zzz");
    if (!time.isValid()) time = QDateTime::fromString(text, Qt::ISODateWithMs);
    if (!time.isValid()) return {};
    time.setTimeZone(QTimeZone::UTC);
    return time;
}

QSqlQuery run(const QSqlDatabase& db, const QString& sql, const QVariantList& values, bool& ok) {
    QSqlQuery query(db);
    query.prepare(sql);
    for (const auto& value : values) query.addBindValue(value);
    if (!query.exec()) {
        qWarning() << "Page trash:" << query.lastError().text();
        ok = false;
    }
    return query;
}

bool execute(const QSqlDatabase& db, const QString& sql, const QVariantList& values = {}) {
    bool ok = true;
    run(db, sql, values, ok);
    return ok;
}

QStringList firstColumn(const QSqlDatabase& db, const QString& sql, const QVariantList& values = {}) {
    bool ok = true;
    auto query = run(db, sql, values, ok);
    QStringList out;
    while (ok && query.next()) out.append(query.value(0).toString());
    return out;
}

// Each page's item root: its topmost ancestor among the given pages (parentById's keys).
QHash<QString, QString> trash_roots(const QHash<QString, QString>& parentById) {
    QHash<QString, QString> roots;
    for (auto it = parentById.cbegin(); it != parentById.cend(); ++it) {
        QString root = it.key();
        QSet<QString> seen{root};
        for (auto parent = parentById.value(root); parentById.contains(parent) && !seen.contains(parent);
             parent = parentById.value(root)) {
            seen.insert(parent);
            root = parent;
        }
        roots.insert(it.key(), root);
    }
    return roots;
}

QHash<QString, QString> parents(const QSqlDatabase& db, const QString& table, const QStringList& ids) {
    QHash<QString, QString> parentById;
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT COALESCE(parent_id, '') FROM %1 WHERE id = ?").arg(table));
    for (const auto& id : ids) {
        query.bindValue(0, id);
        if (query.exec() && query.next()) parentById.insert(id, query.value(0).toString());
        query.finish();
    }
    return parentById;
}

QString placeholders(qsizetype count) {
    QStringList marks;
    marks.fill(QStringLiteral("?"), count);
    return marks.join(',');
}

QVariantList variants(const QStringList& values) {
    QVariantList out;
    out.reserve(values.size());
    for (const auto& value : values) out.append(value);
    return out;
}

} // namespace

QStringList DataStore::pageSubtreeIds(const QString& rootId) const {
    QStringList ids = firstColumn(m_db, QStringLiteral("SELECT id FROM pages WHERE id = ?"), {rootId});
    for (int i = 0; i < ids.size(); ++i) {
        for (const auto& child : firstColumn(m_db, QStringLiteral("SELECT id FROM pages WHERE parent_id = ?"), {ids[i]})) {
            if (!child.isEmpty() && !ids.contains(child)) ids.append(child);
        }
    }
    return ids;
}

QSet<QString> DataStore::trashedPageIds() const {
    const auto ids = firstColumn(m_db, QStringLiteral("SELECT id FROM trashed_pages"));
    return {ids.cbegin(), ids.cend()};
}

QStringList DataStore::movePagesToTrash(const QStringList& pageIds, const QString& trashedAt) {
    if (!m_ready || pageIds.isEmpty()) return {};
    const auto roots = trash_roots(parents(m_db, QStringLiteral("pages"), pageIds));
    const auto insert = QStringLiteral("INSERT OR REPLACE INTO trashed_pages (%1, trash_root_id, trashed_at) "
                                       "SELECT %1, ?, ? FROM pages WHERE id = ?").arg(kPageColumns);
    QStringList moved;
    for (auto it = roots.cbegin(); it != roots.cend(); ++it) {
        const bool ok = execute(m_db, insert, {it.value(), trashedAt, it.key()})
            && execute(m_db, QStringLiteral("DELETE FROM pages WHERE id = ?"), {it.key()})
            && execute(m_db, QStringLiteral("DELETE FROM pending_page_sync WHERE page_id = ?"), {it.key()});
        if (ok) moved.append(it.key());
    }
    return moved;
}

// Takes one page out of trash and back into `pages` as it was, for an incoming version that is
// newer than its deletion. The rest of its item stays in trash, regrouped under new roots.
bool DataStore::detachFromTrash(const QString& pageId) {
    const auto root = firstColumn(m_db, QStringLiteral("SELECT trash_root_id FROM trashed_pages WHERE id = ?"), {pageId});
    if (root.isEmpty()) return false;
    const bool ok = execute(m_db, QStringLiteral("INSERT OR IGNORE INTO pages (%1) SELECT %1 FROM trashed_pages WHERE id = ?")
                                      .arg(kPageColumns), {pageId})
        && execute(m_db, QStringLiteral("DELETE FROM trashed_pages WHERE id = ?"), {pageId});
    if (!ok) return false;
    const auto rest = firstColumn(m_db, QStringLiteral("SELECT id FROM trashed_pages WHERE trash_root_id = ?"), {root.first()});
    const auto regrouped = trash_roots(parents(m_db, QStringLiteral("trashed_pages"), rest));
    for (auto it = regrouped.cbegin(); it != regrouped.cend(); ++it) {
        execute(m_db, QStringLiteral("UPDATE trashed_pages SET trash_root_id = ? WHERE id = ?"), {it.value(), it.key()});
    }
    return true;
}

bool DataStore::saveTrashedPageContent(const QString& pageId, const QString& markdown) {
    return execute(m_db, QStringLiteral("UPDATE trashed_pages SET content_markdown = ? WHERE id = ?"), {markdown, pageId});
}

QVariantList DataStore::trashedPages() const {
    QVariantList items;
    if (!m_ready) return items;
    QSqlQuery query(m_db);
    if (!query.exec(QStringLiteral(
            "SELECT r.id, r.title, r.icon, r.notebook_id, COALESCE(r.parent_id, ''), r.trashed_at, "
            "(SELECT COUNT(*) FROM trashed_pages c WHERE c.trash_root_id = r.id) "
            "FROM trashed_pages r WHERE r.trash_root_id = r.id "
            "ORDER BY r.trashed_at DESC, r.title COLLATE NOCASE, r.id"))) {
        qWarning() << "Page trash:" << query.lastError().text();
        return items;
    }
    while (query.next()) {
        items.append(QVariantMap{{"pageId", query.value(0).toString()},
                                 {"title", query.value(1).toString()},
                                 {"icon", query.value(2).toString()},
                                 {"notebookId", query.value(3).toString()},
                                 {"parentId", query.value(4).toString()},
                                 {"trashedAt", query.value(5).toString()},
                                 {"pageCount", query.value(6).toInt()}});
    }
    return items;
}

bool DataStore::restoreTrashedPage(const QString& pageId) {
    if (!m_ready || pageId.isEmpty()) return false;
    bool ok = true;
    auto root = run(m_db, QStringLiteral("SELECT COALESCE(parent_id, ''), depth, notebook_id, sort_order FROM trashed_pages "
                                         "WHERE id = ? AND trash_root_id = id"), {pageId}, ok);
    if (!ok || !root.next()) return false;
    const auto parentId = root.value(0).toString();
    const int depth = root.value(1).toInt();
    const auto notebookId = root.value(2).toString();
    const int sortOrder = root.value(3).toInt();
    root.finish();

    // Back where it was: under its original parent, or at its old place among the notebook's top
    // pages. If the parent page is gone, at the top of the notebook; if the notebook is gone too,
    // at the top of the loose notes.
    auto parent = run(m_db, QStringLiteral("SELECT notebook_id, depth FROM pages WHERE id = ?"), {parentId}, ok);
    const bool parentExists = !parentId.isEmpty() && parent.next();
    const bool notebookExists = notebookId.isEmpty()
        || !firstColumn(m_db, QStringLiteral("SELECT id FROM notebooks WHERE id = ?"), {notebookId}).isEmpty();
    const auto targetNotebook = parentExists ? parent.value(0).toString()
        : notebookExists ? notebookId : QStringLiteral("");
    const int targetDepth = parentExists ? parent.value(1).toInt() + 1 : 0;
    parent.finish();
    const bool keepsPlace = parentExists || (parentId.isEmpty() && notebookExists);
    const auto topOrder = firstColumn(m_db, QStringLiteral("SELECT MIN(sort_order) - 1 FROM pages "
                                                           "WHERE notebook_id = ? AND COALESCE(parent_id, '') = ''"),
                                      {targetNotebook});
    const int targetOrder = keepsPlace ? sortOrder
        : (topOrder.isEmpty() || topOrder.first().isEmpty()) ? 0 : topOrder.first().toInt();

    // A page that came back by sync in the meantime keeps its live version.
    const auto ids = firstColumn(m_db, QStringLiteral("SELECT id FROM trashed_pages WHERE trash_root_id = ? "
                                                      "AND id NOT IN (SELECT id FROM pages)"), {pageId});
    const auto marks = placeholders(ids.size());
    // Newer than every deletion record for these pages, by more than the delete-vs-edit margin,
    // so the deletion records still held by peers can no longer remove the page.
    const auto lastDeleted = firstColumn(m_db, QStringLiteral("SELECT MAX(deleted_at) FROM deleted_pages "
                                                              "WHERE page_id IN (%1)").arg(marks), variants(ids));
    const auto deletedTime = lastDeleted.isEmpty() ? QDateTime() : parse(lastDeleted.first());
    const auto now = QDateTime::currentDateTimeUtc();
    const auto updatedAt = timestamp(deletedTime.isValid() ? std::max(now, deletedTime.addMSecs(kRestoreAfterDeletionMs)) : now);

    if (!m_db.transaction()) return false;
    const auto idValues = variants(ids);
    ok = ids.isEmpty() || (
        execute(m_db, QStringLiteral("INSERT INTO pages (%1) SELECT %1 FROM trashed_pages WHERE id IN (%2)")
                          .arg(kPageColumns, marks), idValues)
        && execute(m_db, QStringLiteral("UPDATE pages SET notebook_id = ?, depth = depth + ?, updated_at = ? WHERE id IN (%1)")
                             .arg(marks), QVariantList{targetNotebook, targetDepth - depth, updatedAt} + idValues)
        && execute(m_db, QStringLiteral("DELETE FROM deleted_pages WHERE page_id IN (%1)").arg(marks), idValues)
        // Full content, not a patch: a peer that purged the page has no base to patch.
        && execute(m_db, QStringLiteral("INSERT OR REPLACE INTO pending_page_sync (page_id, base_updated_at, "
                                        "base_content_markdown, updated_at, content_patch, content_markdown, force_full) "
                                        "SELECT id, '', '', updated_at, '', content_markdown, 1 FROM pages WHERE id IN (%1)")
                             .arg(marks), idValues));
    ok = ok && (!ids.contains(pageId)
                || execute(m_db, QStringLiteral("UPDATE pages SET parent_id = ?, sort_order = ? WHERE id = ?"),
                           {parentExists ? parentId : QStringLiteral(""), targetOrder, pageId}))
        && execute(m_db, QStringLiteral("DELETE FROM trashed_pages WHERE trash_root_id = ?"), {pageId});
    if (!ok || !m_db.commit()) {
        m_db.rollback();
        emit error(tr("Failed to restore the page from Trash"));
        return false;
    }
    emit pagesChanged();
    return true;
}

bool DataStore::purgeTrashedPage(const QString& pageId) {
    if (!m_ready || pageId.isEmpty()) return false;
    if (firstColumn(m_db, QStringLiteral("SELECT id FROM trashed_pages WHERE id = ? AND trash_root_id = id"), {pageId}).isEmpty())
        return false;
    if (!m_db.transaction()) return false;
    // Deletion records stay: they are sync data, and purging is never sent to peers.
    // A page that is also live again (re-created by sync) keeps its history.
    const auto item = QStringLiteral("(SELECT id FROM trashed_pages WHERE trash_root_id = ? AND id NOT IN (SELECT id FROM pages))");
    bool ok = true;
    for (const auto* table : {"page_history_entries", "page_history_state", "page_history_settings", "page_conflicts"}) {
        ok = ok && execute(m_db, QStringLiteral("DELETE FROM %1 WHERE page_id IN %2").arg(QLatin1String(table), item), {pageId});
    }
    ok = ok && execute(m_db, QStringLiteral("DELETE FROM trashed_pages WHERE trash_root_id = ?"), {pageId});
    if (!ok || !m_db.commit()) {
        m_db.rollback();
        emit error(tr("Failed to delete the page permanently"));
        return false;
    }
    emit pagesChanged();
    return true;
}

void DataStore::purgeExpiredTrashedPages(const QDateTime& nowUtc) {
    const int days = trashRetentionDays();
    if (!m_ready || days <= 0) return;
    const auto expired = firstColumn(m_db, QStringLiteral("SELECT id FROM trashed_pages WHERE trash_root_id = id AND trashed_at < ?"),
                                     {timestamp(nowUtc.addDays(-days))});
    for (const auto& id : expired) purgeTrashedPage(id);
}

} // namespace zinc::ui
