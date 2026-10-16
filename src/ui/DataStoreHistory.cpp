#include "ui/DataStore.hpp"
#include "ui/TextDiff.hpp"

#include <QDateTime>
#include <QSettings>
#include <QSqlQuery>
#include <QSqlError>
#include <QUuid>
#include <QDebug>
#include <algorithm>

namespace zinc::ui {
namespace {
constexpr qint64 dayMs = 86400000;

bool execute(const QSqlDatabase& db, const QString& sql, const QVariantList& values = {}) {
    QSqlQuery query(db);
    query.prepare(sql);
    for (const auto& value : values) query.addBindValue(value);
    if (query.exec()) return true;
    qWarning() << "Page history:" << query.lastError().text();
    return false;
}

// Line coordinates are only for grouping; the existing diff codec stores the deltas.
QPair<int, int> changedLines(const QString& before, const QString& after) {
    if (before == after) return {-1, -1}; // title-only edit
    qsizetype prefix = 0, suffix = 0;
    while (prefix < before.size() && prefix < after.size() && before[prefix] == after[prefix]) ++prefix;
    while (suffix < before.size() - prefix && suffix < after.size() - prefix &&
           before[before.size() - suffix - 1] == after[after.size() - suffix - 1]) ++suffix;
    return {static_cast<int>(before.left(prefix).count('\n')),
            static_cast<int>(std::max(before.left(before.size() - suffix).count('\n'),
                                      after.left(after.size() - suffix).count('\n')))};
}

bool sameGroup(qint64 now, qint64 started, qint64 lastTime,
               int first, int last, int previousFirst, int previousLast) {
    if (now - started > 600000) return false;
    if (now - lastTime <= 120000) return true;
    if (first < 0 || previousFirst < 0) return first == previousFirst;
    return first <= previousLast + 3 && last >= previousFirst - 3;
}
} // namespace

int DataStore::pageHistoryDefaultDays() const {
    return std::clamp(QSettings().value("history/default_days", 0).toInt(), 0, 36500);
}

void DataStore::setPageHistoryDefaultDays(int days) {
    days = std::clamp(days, 0, 36500);
    if (days == pageHistoryDefaultDays()) return;
    capturePageHistory();
    QSettings().setValue("history/default_days", days);
    updatePageHistoryRetention();
    emit pageHistoryDefaultDaysChanged();
    emit pageHistorySettingsChanged({});
}

int DataStore::pageHistoryOverrideDays(const QString& pageId) const {
    if (!m_ready) return -1;
    QSqlQuery query(m_db);
    query.prepare("SELECT days FROM page_history_settings WHERE page_id = ?");
    query.addBindValue(pageId);
    return query.exec() && query.next() ? query.value(0).toInt() : -1;
}

int DataStore::pageHistoryDays(const QString& pageId) const {
    const int override = pageHistoryOverrideDays(pageId);
    return override < 0 ? pageHistoryDefaultDays() : override;
}

void DataStore::setPageHistoryDays(const QString& pageId, int days) {
    if (!m_ready || pageId.isEmpty() || getPage(pageId).isEmpty()) return;
    capturePageHistory();
    const bool ok = days < 0
        ? execute(m_db, "DELETE FROM page_history_settings WHERE page_id = ?", {pageId})
        : execute(m_db, "INSERT INTO page_history_settings(page_id, days) VALUES (?, ?) "
                        "ON CONFLICT(page_id) DO UPDATE SET days = excluded.days",
                  {pageId, std::clamp(days, 0, 36500)});
    if (!ok) return;
    // A baseline without any revisions can be refreshed when recording resumes.
    execute(m_db, "DELETE FROM page_history_state WHERE page_id = ? AND NOT EXISTS "
                  "(SELECT 1 FROM page_history_entries WHERE page_id = ?)", {pageId, pageId});
    ensurePageHistoryBaseline(pageId);
    updatePageHistoryRetention();
    emit pageHistorySettingsChanged(pageId);
}

void DataStore::ensurePageHistoryBaseline(const QString& pageId) {
    if (!m_ready || pageHistoryDays(pageId) <= 0) return;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    execute(m_db, "INSERT OR IGNORE INTO page_history_state "
                  "(page_id, title, content_markdown, recorded_at, expires_at) "
                  "SELECT id, title, content_markdown, ?, ? FROM pages WHERE id = ?",
            {now, now + pageHistoryDays(pageId) * dayMs, pageId});
}

bool DataStore::prunePageHistory() {
    if (!m_ready) return true;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    return execute(m_db, "DELETE FROM page_history_entries WHERE expires_at <= ?", {now})
        && execute(m_db, "DELETE FROM page_history_state WHERE expires_at <= ?", {now});
}

void DataStore::updatePageHistoryRetention() {
    if (!m_ready) return;
    const auto days = pageHistoryDefaultDays();
    // Off stops new captures; retained revisions keep their existing expiry dates.
    for (const auto& table : {QStringLiteral("page_history_state"), QStringLiteral("page_history_entries")}) {
        execute(m_db, QString("UPDATE %1 SET expires_at = recorded_at + ? * COALESCE("
                             "(SELECT days FROM page_history_settings WHERE page_id = %1.page_id), ?) "
                             "WHERE COALESCE((SELECT days FROM page_history_settings WHERE page_id = %1.page_id), ?) > 0")
                          .arg(table), {dayMs, days, days});
    }
    prunePageHistory();
}

bool DataStore::capturePageHistory() {
    if (!m_ready) return true;
    if (!m_db.isOpen()) {
        emit error(QStringLiteral("Failed to record page history: database is closed"));
        return false;
    }
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const int defaultDays = pageHistoryDefaultDays();
    if (!m_db.transaction()) {
        emit error(QStringLiteral("Failed to start page history transaction"));
        return false;
    }
    // Also seed pages created/imported since the last capture. Only enabled pages qualify.
    bool ok = prunePageHistory() && execute(m_db, "INSERT OR IGNORE INTO page_history_state "
                           "(page_id, title, content_markdown, recorded_at, expires_at) "
                           "SELECT p.id, p.title, p.content_markdown, ?, ? + ? * COALESCE(s.days, ?) "
                           "FROM pages p LEFT JOIN page_history_settings s ON s.page_id = p.id "
                           "WHERE COALESCE(s.days, ?) > 0 AND NOT EXISTS "
                           "(SELECT 1 FROM page_history_state h WHERE h.page_id = p.id)",
                      {now, now, dayMs, defaultDays, defaultDays});
    QSqlQuery query(m_db);
    query.prepare("SELECT p.id, p.title, p.content_markdown, h.title, h.content_markdown, h.recorded_at, "
                  "COALESCE(s.days, ?) FROM pages p JOIN page_history_state h ON h.page_id = p.id "
                  "LEFT JOIN page_history_settings s ON s.page_id = p.id "
                  "WHERE COALESCE(s.days, ?) > 0 AND (p.title <> h.title OR p.content_markdown <> h.content_markdown)");
    query.addBindValue(defaultDays);
    query.addBindValue(defaultDays);
    ok = ok && query.exec();
    QStringList changedPages;
    TextDiff diff;
    while (ok && query.next()) {
        const auto id = query.value(0).toString();
        const auto title = query.value(1).toString();
        const auto content = query.value(2).toString();
        const auto previousTitle = query.value(3).toString();
        const auto previousContent = query.value(4).toString();
        const auto previousTime = query.value(5).toLongLong();
        const auto expires = now + query.value(6).toLongLong() * dayMs;
        const auto reversePatch = diff.computeContentPatch(content, previousContent);
        if (content != previousContent && reversePatch.isEmpty()) { ok = false; break; }
        const auto [first, last] = changedLines(previousContent, content);
        auto groupId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        auto groupStart = now;
        QSqlQuery previous(m_db);
        previous.prepare("SELECT group_id, group_started_at, recorded_at, first_line, last_line "
                         "FROM page_history_entries WHERE page_id = ? ORDER BY id DESC LIMIT 1");
        previous.addBindValue(id);
        if (!previous.exec()) { ok = false; break; }
        if (previous.next() &&
            sameGroup(now, previous.value(1).toLongLong(), previous.value(2).toLongLong(),
                      first, last, previous.value(3).toInt(), previous.value(4).toInt())) {
            groupId = previous.value(0).toString();
            groupStart = previous.value(1).toLongLong();
        }
        ok = execute(m_db, "INSERT INTO page_history_entries "
                          "(page_id, recorded_at, expires_at, previous_recorded_at, previous_title, reverse_patch, "
                          "group_id, group_started_at, first_line, last_line) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                     {id, now, expires, previousTime, previousTitle,
                      reversePatch.isNull() ? QStringLiteral("") : reversePatch, groupId, groupStart, first, last});
        ok = ok && execute(m_db, "UPDATE page_history_state SET title = ?, content_markdown = ?, "
                                "recorded_at = ?, expires_at = ? WHERE page_id = ?", {title, content, now, expires, id});
        changedPages.append(id);
    }
    query.finish();
    if (!ok || !m_db.commit()) {
        m_db.rollback();
        emit error(QStringLiteral("Failed to record page history"));
        return false;
    }
    for (const auto& id : changedPages) emit pageHistoryChanged(id);
    return true;
}

QVariantList DataStore::getPageHistory(const QString& pageId) {
    QVariantList versions;
    if (!m_ready) return versions;
    prunePageHistory();
    QSqlQuery state(m_db);
    state.prepare("SELECT title, content_markdown FROM page_history_state WHERE page_id = ?");
    state.addBindValue(pageId);
    if (!state.exec() || !state.next()) return versions;
    auto title = state.value(0).toString();
    auto content = state.value(1).toString();
    state.finish();
    QSqlQuery query(m_db);
    query.prepare("SELECT id, recorded_at, previous_recorded_at, previous_title, reverse_patch, group_id, expires_at "
                  "FROM page_history_entries WHERE page_id = ? ORDER BY id DESC");
    query.addBindValue(pageId);
    if (!query.exec()) return versions;
    qint64 baselineTime = 0, baselineExpires = 0;
    while (query.next()) {
        const auto before = TextDiff::applyContentPatchStatic(content, query.value(4).toString());
        const auto previousTitle = query.value(3).toString();
        const auto group = query.value(5).toString();
        baselineTime = query.value(2).toLongLong();
        baselineExpires = query.value(6).toLongLong() - query.value(1).toLongLong() + baselineTime;
        if (!versions.isEmpty() && versions.last().toMap().value("groupId").toString() == group) {
            auto version = versions.last().toMap();
            version["previousContent"] = before;
            version["previousTitle"] = previousTitle;
            version["startedAt"] = baselineTime;
            version["changeCount"] = version.value("changeCount").toInt() + 1;
            versions.last() = version;
        } else {
            versions.append(QVariantMap{{"id", query.value(0)}, {"recordedAt", query.value(1)},
                {"startedAt", baselineTime}, {"groupId", group}, {"changeCount", 1},
                {"title", title}, {"content", content}, {"previousTitle", previousTitle}, {"previousContent", before}});
        }
        title = previousTitle;
        content = before;
    }
    if (!versions.isEmpty() && baselineExpires > QDateTime::currentMSecsSinceEpoch()) {
        versions.append(QVariantMap{{"id", 0}, {"recordedAt", baselineTime}, {"startedAt", baselineTime},
            {"groupId", QStringLiteral("baseline")}, {"changeCount", 0}, {"title", title}, {"content", content},
            {"previousTitle", title}, {"previousContent", content}});
    }
    return versions;
}
} // namespace zinc::ui
