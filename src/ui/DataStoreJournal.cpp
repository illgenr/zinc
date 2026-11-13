#include "ui/DataStore.hpp"
#include "ui/Journal.hpp"
#include "ui/MarkdownBlocks.hpp"

#include <QHash>
#include <QSet>
#include <QSettings>
#include <QSqlError>
#include <QSqlQuery>
#include <QDebug>
#include <algorithm>

namespace zinc::ui {
namespace {

constexpr const char* kSettingsJournalPathPattern = "journal/path_pattern";
const QString kDayPageIcon = QStringLiteral("📅");
const QString kPeriodPageIcon = QStringLiteral("🗓️");

QDate iso_date(const QString& text) {
    return QDate::fromString(text.trimmed(), Qt::ISODate);
}

struct JournalPage {
    journal::PageNode node;
    int depth = 0;
    int sortOrder = 0;
};

QList<JournalPage> journal_pages(const QSqlDatabase& db) {
    QList<JournalPage> pages;
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral(
            "SELECT id, notebook_id, COALESCE(parent_id, ''), title, depth, sort_order FROM pages "
            "ORDER BY sort_order, created_at"))) {
        qWarning() << "DataStore: journal pages query failed:" << query.lastError().text();
        return pages;
    }
    while (query.next()) {
        pages << JournalPage{{query.value(0).toString(), query.value(1).toString(), query.value(2).toString(),
                              query.value(3).toString()},
                             query.value(4).toInt(), query.value(5).toInt()};
    }
    return pages;
}

QList<journal::PageNode> page_nodes(const QList<JournalPage>& pages) {
    QList<journal::PageNode> nodes;
    nodes.reserve(pages.size());
    for (const auto& page : pages) nodes << page.node;
    return nodes;
}

const JournalPage* page_by_id(const QList<JournalPage>& pages, const QString& id) {
    const auto it = std::find_if(pages.cbegin(), pages.cend(), [&](const JournalPage& p) { return p.node.id == id; });
    return it == pages.cend() ? nullptr : &*it;
}

QSet<QString> subtree_ids(const QList<JournalPage>& pages, const QString& rootId) {
    QHash<QString, QStringList> children;
    for (const auto& page : pages) children[page.node.parentId] << page.node.id;
    QSet<QString> ids{rootId};
    QStringList pending{rootId};
    while (!pending.isEmpty()) {
        for (const auto& child : children.value(pending.takeLast())) {
            if (!ids.contains(child)) {
                ids.insert(child);
                pending << child;
            }
        }
    }
    return ids;
}

QVariantMap journal_item(const QDate& date, const QString& pageId, const QString& pageTitle,
                         const journal::Entry& entry, const QString& text, const QString& kind) {
    return {
        {QStringLiteral("date"), date.toString(Qt::ISODate)},
        {QStringLiteral("pageId"), pageId},
        {QStringLiteral("pageTitle"), pageTitle},
        {QStringLiteral("blockIndex"), entry.blockIndex},
        {QStringLiteral("text"), text.isEmpty() ? pageTitle : text},
        {QStringLiteral("kind"), kind},
        {QStringLiteral("todo"), entry.kind == journal::EntryKind::Todo},
        {QStringLiteral("checked"), entry.checked},
    };
}

} // namespace

QString DataStore::defaultJournalPathPattern() const {
    return journal::defaultPathPattern();
}

QStringList DataStore::journalPathTitles(const QString& pattern, const QString& date) const {
    const auto day = iso_date(date);
    if (!day.isValid()) return {};
    QStringList titles;
    for (const auto& segment : journal::dailyPath(pattern, day)) titles << segment.title;
    return titles;
}

QString DataStore::journalPathPattern() const {
    auto settings = uiStateSettings();
    const auto stored = settings ? settings->value(QString::fromLatin1(kSettingsJournalPathPattern)).toString().trimmed()
                                 : QString();
    return stored.isEmpty() ? journal::defaultPathPattern() : stored;
}

void DataStore::setJournalPathPattern(const QString& pattern) {
    auto settings = uiStateSettings();
    if (!settings) return;
    const auto before = journalPathPattern();
    const auto trimmed = pattern.trimmed();
    if (trimmed.isEmpty() || trimmed == journal::defaultPathPattern()) {
        settings->remove(QString::fromLatin1(kSettingsJournalPathPattern));
    } else {
        settings->setValue(QString::fromLatin1(kSettingsJournalPathPattern), trimmed);
    }
    settings.reset();
    if (journalPathPattern() != before) emit journalPathPatternChanged();
}

QString DataStore::dailyPageId(const QString& date) {
    const auto day = iso_date(date);
    if (!m_ready || !day.isValid()) return {};
    const auto path = journal::dailyPath(journalPathPattern(), day);
    return journal::resolvePath(page_nodes(journal_pages(m_db)), path, defaultNotebookId()).last();
}

QString DataStore::ensureDailyPage(const QString& date) {
    const auto day = iso_date(date);
    if (!m_ready || !day.isValid()) return {};
    const auto path = journal::dailyPath(journalPathPattern(), day);
    const auto notebookId = ensureDefaultNotebook();
    auto pages = journal_pages(m_db);
    const auto ids = journal::resolvePath(page_nodes(pages), path, notebookId);
    if (!ids.last().isEmpty()) return ids.last();

    int nextSortOrder = 0;
    for (const auto& page : pages) nextSortOrder = std::max(nextSortOrder, page.sortOrder + 1);

    m_db.transaction();
    QString parentId;
    for (qsizetype i = 0; i < path.size(); ++i) {
        if (!ids.at(i).isEmpty()) {
            parentId = ids.at(i);
            continue;
        }
        const auto* parent = page_by_id(pages, parentId);
        const auto& segment = path.at(i);
        // Like the page tree: children keep their parent's notebook and sit one level deeper;
        // a notebook's top-level pages are at depth 1.
        const auto pageNotebookId = parent ? parent->node.notebookId : notebookId;
        const int depth = parent ? parent->depth + 1 : 1;
        const auto id = insertPage(
            journal::stablePageId(parent ? parentId : journal::rootParentKey(notebookId), segment.title),
            segment.title, parentId, pageNotebookId, depth, nextSortOrder++,
            segment.period == journal::Period::Day ? kDayPageIcon
            : segment.period == journal::Period::None ? QStringLiteral("📄") : kPeriodPageIcon,
            journal::periodPageMarkdown(segment.period, day));
        if (id.isEmpty()) {
            m_db.rollback();
            return {};
        }
        pages << JournalPage{{id, pageNotebookId, parentId, segment.title}, depth, nextSortOrder - 1};
        parentId = id;
    }
    m_db.commit();
    emit pagesChanged();
    return parentId;
}

bool DataStore::appendDailyItem(const QString& date, const QString& text) {
    if (text.simplified().isEmpty()) return false;
    const auto pageId = ensureDailyPage(date);
    if (pageId.isEmpty()) return false;
    return savePageContentMarkdown(pageId, journal::appendItem(getPageContentMarkdown(pageId), text));
}

QVariantMap DataStore::journalEntries(const QString& first, const QString& last, const QString& scopePageId) {
    const auto from = iso_date(first);
    const auto to = iso_date(last);
    QVariantMap dayPages;
    QVariantList items;
    const QVariantMap empty{{QStringLiteral("pages"), dayPages}, {QStringLiteral("items"), items}};
    if (!m_ready || !from.isValid() || !to.isValid() || from > to || from.daysTo(to) > 400) return empty;

    const auto pages = journal_pages(m_db);
    const auto nodes = page_nodes(pages);
    const auto pattern = journalPathPattern();
    const auto notebookId = defaultNotebookId();
    QHash<QString, QDate> dayOfPage;
    for (auto day = from; day <= to; day = day.addDays(1)) {
        const auto id = journal::resolvePath(nodes, journal::dailyPath(pattern, day), notebookId).last();
        if (id.isEmpty()) continue;
        dayPages.insert(day.toString(Qt::ISODate), id);
        dayOfPage.insert(id, day);
    }
    const auto scope = scopePageId.isEmpty() ? QSet<QString>() : subtree_ids(pages, scopePageId);
    const auto inScope = [&](const QString& id) { return scope.isEmpty() || scope.contains(id); };

    // Only pages that may hold a date, and the day pages, are parsed.
    QSqlQuery pagesWithContent(m_db);
    const auto dayIds = dayOfPage.keys();
    pagesWithContent.prepare(QStringLiteral(
        "SELECT id, title, content_markdown FROM pages "
        "WHERE content_markdown GLOB '*[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]*' "
        "   OR (content_markdown <> '' AND id IN (%1)) "
        "ORDER BY sort_order, created_at")
        .arg(dayIds.isEmpty() ? QStringLiteral("''") : QStringList(dayIds.size(), QStringLiteral("?")).join(QLatin1Char(','))));
    for (const auto& id : dayIds) pagesWithContent.addBindValue(id);
    if (!pagesWithContent.exec()) {
        qWarning() << "DataStore: journal entries query failed:" << pagesWithContent.lastError().text();
        return empty;
    }

    MarkdownBlocks codec;
    struct Sorted { QDate date; int kind; QVariantMap item; };
    QList<Sorted> found;
    while (pagesWithContent.next()) {
        const auto pageId = pagesWithContent.value(0).toString();
        // A built-in page's dates are examples (the template variable reference), not plans.
        if (!inScope(pageId) || isBuiltInPage(pageId)) continue;
        const auto title = pagesWithContent.value(1).toString();
        const auto entries = journal::textEntries(codec.parse(pagesWithContent.value(2).toString()));
        const auto pageDay = dayOfPage.value(pageId);
        if (pageDay.isValid()) {
            for (const auto& entry : entries) {
                if (entry.kind == journal::EntryKind::Text) continue;
                found << Sorted{pageDay, 0, journal_item(pageDay, pageId, title, entry, journal::plainText(entry.text).simplified(),
                                                         QStringLiteral("daily"))};
            }
        }
        for (const auto& ref : journal::dateReferences(entries)) {
            if (ref.date < from || ref.date > to || ref.date == pageDay) continue;
            found << Sorted{ref.date, 1, journal_item(ref.date, pageId, title, ref.entry, ref.text, QStringLiteral("reference"))};
        }
    }
    std::stable_sort(found.begin(), found.end(), [](const Sorted& a, const Sorted& b) {
        return a.date != b.date ? a.date < b.date : a.kind < b.kind;
    });
    for (const auto& f : found) items << f.item;
    return {{QStringLiteral("pages"), dayPages}, {QStringLiteral("items"), items}};
}

} // namespace zinc::ui
