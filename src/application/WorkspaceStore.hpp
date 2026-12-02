#pragma once

// Storage seams of the application service. Operations are written against these pure interfaces;
// src/ui/application/ implements them over DataStore (and, in milestone 3, the live editors).

#include <QList>
#include <QString>

#include <optional>

namespace zinc::application {

enum class PageKind { Note, BuiltIn, File };

[[nodiscard]] inline QString pageKindString(PageKind kind) {
    switch (kind) {
    case PageKind::BuiltIn: return QStringLiteral("built-in");
    case PageKind::File: return QStringLiteral("file");
    case PageKind::Note: break;
    }
    return QStringLiteral("note");
}

struct NotebookRow {
    QString notebookId;
    QString name;
};

// A row of the page list (DataStore order: sort_order, created_at). Empty strings mean "none".
struct PageRow {
    QString pageId;
    QString notebookId;
    QString title;
    QString parentId;
    QString icon;
    bool readOnly = false;
    int depth = 0;
    PageKind kind = PageKind::Note;
    QString createdAt;
    QString updatedAt;
};

struct SearchHit {
    QString pageId;
    QString pageTitle;
    int blockIndex = -1;
    QString snippet;
    double rank = 0.0;
};

struct TrashedPageSummary {
    QString pageId;
    QString title;
    QString icon;
    QString notebookId;
    QString parentId;
    QString trashedAt;
    int pageCount = 1;
};

struct PageHistoryEntry {
    qint64 id = 0;
    QString groupId;
    qint64 recordedAt = 0;
    qint64 startedAt = 0;
    int changeCount = 0;
    QString title;
    QString markdown;
    QString previousTitle;
    QString previousMarkdown;
};

struct PageRecord {
    PageRow row;
    int depth = 0;
    int sortOrder = 0;
    PageKind kind = PageKind::Note;
    QString readOnlyReason;  // "built-in", "file-page", "shared-view" or empty
    QString createdAt;
    QString updatedAt;
};

// Row written by pages.create (same fields the legacy CLI passed to DataStore::savePage).
struct NewPageRow {
    QString pageId;
    QString title;
    QString parentId;
    int depth = 0;
    QString notebookId;
    bool includeNotebookId = false;  // false lets the store apply its default-notebook rule
};

class WorkspaceStore {
public:
    virtual ~WorkspaceStore() = default;

    // Token of the open workspace (docs/application-api.md section 4).
    [[nodiscard]] virtual QString token() const = 0;

    [[nodiscard]] virtual QList<NotebookRow> notebooks() = 0;
    [[nodiscard]] virtual QList<PageRow> pages() = 0;
    // Resolves notes, the built-in page and file pages; trashed pages and other workspaces' ids are absent.
    [[nodiscard]] virtual std::optional<PageRecord> page(const QString& pageId) = 0;
    [[nodiscard]] virtual bool notebookExists(const QString& notebookId) = 0;
    [[nodiscard]] virtual QList<SearchHit> searchPages(const QString& query, int limit) = 0;
    [[nodiscard]] virtual QList<TrashedPageSummary> trashedPages() = 0;
    [[nodiscard]] virtual QString journalPathPattern() = 0;
    [[nodiscard]] virtual QString dailyPageId(const QString& date) = 0;
    [[nodiscard]] virtual QList<PageHistoryEntry> pageHistory(const QString& pageId) = 0;

    // Effects. They go through the store's normal paths (history, tombstones, sync bookkeeping).
    [[nodiscard]] virtual QString createNotebook(const QString& name) = 0;  // empty on failure
    [[nodiscard]] virtual bool renameNotebook(const QString& notebookId, const QString& name) = 0;
    virtual void deleteNotebook(const QString& notebookId, bool deletePages) = 0;
    virtual void savePage(const NewPageRow& row) = 0;
    [[nodiscard]] virtual QString createPageFromTemplate(const QString& templatePageId, const QString& title,
                                                         const QString& parentId, const QString& notebookId,
                                                         int depth, bool expandMacros) = 0;
    [[nodiscard]] virtual QString ensureDailyPage(const QString& date) = 0;
    [[nodiscard]] virtual bool renamePage(const QString& pageId, const QString& title) = 0;
    [[nodiscard]] virtual bool movePage(const QString& pageId, const QString& targetNotebookId, const QString& targetParentId, bool toLoose) = 0;
    virtual void deletePage(const QString& pageId) = 0;
    [[nodiscard]] virtual bool restoreTrashedPage(const QString& pageId) = 0;
};

} // namespace zinc::application
