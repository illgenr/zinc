#pragma once

#include <QDate>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantList>

// Pure helpers for the journal: where a day's page lives, the stable ids that let two devices
// create the same page without duplicating it, and the dated lines found in page Markdown.
namespace zinc::ui::journal {

enum class Period { None, Year, Month, Week, Day };

struct PathSegment {
    QString title;
    Period period = Period::None;
};

// Segments separated by "/" with template %macros (TemplateMacros.hpp) expanded for the day.
QString defaultPathPattern();

// The page titles from the journal root down to the day's page. Blank segments are dropped, a
// blank pattern falls back to the default, and a pattern whose last segment names no day gets
// a "%date" segment. Names are English: they are stored page titles.
QList<PathSegment> dailyPath(const QString& pattern, const QDate& date);

// A name-based (v5) UUID for a journal page. Every device derives the same id for the same
// place, so pages created offline on two devices sync as one page.
QString stablePageId(const QString& parentKey, const QString& title);

// The parent key of a journal root page.
QString rootParentKey(const QString& notebookId);

struct PageNode {
    QString id;
    QString notebookId;
    QString parentId;
    QString title;
};

// The page id for each path segment, or "" from the first one that does not exist. A segment
// matches a child with its title, or else the page with its stable id (renamed or moved). The
// root is looked for in `preferredNotebookId` first. `pages` is in tree order.
QStringList resolvePath(const QList<PageNode>& pages, const QList<PathSegment>& path,
                        const QString& preferredNotebookId);

// The Markdown a new year, month or week page starts with: a journal calendar of its period.
// Empty for other periods.
QString periodPageMarkdown(Period period, const QDate& date);

enum class EntryKind { Text, Bullet, Todo };

// One line of text in a page: a paragraph, heading or quote line, a list item or a to-do.
struct Entry {
    int blockIndex = 0;
    EntryKind kind = EntryKind::Text;
    int depth = 0;
    bool checked = false;
    QString text; // inline Markdown, without the list marker
};

QList<Entry> textEntries(const QVariantList& blocks);

struct DateReference {
    QDate date;
    Entry entry;
    QString text; // plain text without the dates, prefixed by the time when it had one
};

// Each ISO date in an entry (bare, as the editor renders it, or as a zinc://date/ link).
QList<DateReference> dateReferences(const QList<Entry>& entries);

// Inline Markdown as plain text.
QString plainText(const QString& markdown);

// Page Markdown with `text` appended as a bullet.
QString appendItem(const QString& markdown, const QString& text);

} // namespace zinc::ui::journal
