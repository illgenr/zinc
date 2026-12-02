#pragma once

// DataStore-backed implementations of the application seams (src/application/): the workspace
// store and the HEADLESS document adapter. Content edits here go through
// DataStore::savePageContentMarkdown, so history baselines and sync bookkeeping are the normal ones.
// Until milestone 2 there is no live-editor routing: these services open storage directly and are not
// safe concurrently with a running GUI (docs/application-api.md section 11).
//
// Part B (live documents) plugs in by wrapping `HeadlessDocumentAdapterFactory` in a factory that
// consults a LiveDocumentRegistry first and falls back to it for pages without an editor; operations
// only ever see `application::DocumentAdapterFactory`.

#include <memory>

#include "application/DocumentAdapter.hpp"
#include "application/ExecutionContext.hpp"
#include "application/WorkspaceStore.hpp"

namespace zinc::ui {

class DataStore;
class LiveDocumentRegistry;
class LiveDocumentAdapterFactory;

class DataStoreWorkspace final : public application::WorkspaceStore {
public:
    explicit DataStoreWorkspace(DataStore& store) : store_(store) {}

    [[nodiscard]] QString token() const override;
    [[nodiscard]] QList<application::NotebookRow> notebooks() override;
    [[nodiscard]] QList<application::PageRow> pages() override;
    [[nodiscard]] std::optional<application::PageRecord> page(const QString& pageId) override;
    [[nodiscard]] bool notebookExists(const QString& notebookId) override;
    [[nodiscard]] QList<application::SearchHit> searchPages(const QString& query, int limit) override;
    [[nodiscard]] QList<application::TrashedPageSummary> trashedPages() override;
    [[nodiscard]] QString journalPathPattern() override;
    [[nodiscard]] QString dailyPageId(const QString& date) override;
    [[nodiscard]] QList<application::PageHistoryEntry> pageHistory(const QString& pageId) override;
    [[nodiscard]] QString createNotebook(const QString& name) override;
    [[nodiscard]] bool renameNotebook(const QString& notebookId, const QString& name) override;
    void deleteNotebook(const QString& notebookId, bool deletePages) override;
    void savePage(const application::NewPageRow& row) override;
    [[nodiscard]] QString createPageFromTemplate(const QString& templatePageId, const QString& title,
                                                 const QString& parentId, const QString& notebookId,
                                                 int depth, bool expandMacros) override;
    [[nodiscard]] QString ensureDailyPage(const QString& date) override;
    [[nodiscard]] bool renamePage(const QString& pageId, const QString& title) override;
    [[nodiscard]] bool movePage(const QString& pageId, const QString& targetNotebookId, const QString& targetParentId, bool toLoose) override;
    void deletePage(const QString& pageId) override;
    [[nodiscard]] bool restoreTrashedPage(const QString& pageId) override;

private:
    DataStore& store_;
};

class HeadlessDocumentAdapterFactory final : public application::DocumentAdapterFactory {
public:
    explicit HeadlessDocumentAdapterFactory(DataStore& store) : store_(store) {}

    [[nodiscard]] application::ApiResult<std::unique_ptr<application::DocumentAdapter>> adapterFor(
        const QString& pageId, application::DocumentIntent intent) override;

private:
    DataStore& store_;
};

// Bundles the services over one DataStore and builds execution contexts for adapters.
class DataStoreServices {
public:
    // With a registry the document seam is live: pages held by an editor are read and edited through
    // that editor, other pages through DataStore (milestone 1 part B). Without one it is headless.
    explicit DataStoreServices(DataStore& store, LiveDocumentRegistry* registry = nullptr);
    ~DataStoreServices();

    // Trusted local user (legacy CLI, developer console, `zinc api`): the four workspace/document
    // capabilities; `unbounded` skips API transport limits so historical output is unchanged.
    [[nodiscard]] application::ExecutionContext context(bool unbounded) const;
    [[nodiscard]] application::ExecutionContext legacyContext() const { return context(true); }

private:
    DataStore& store_;
    LiveDocumentRegistry* registry_ = nullptr;
    mutable DataStoreWorkspace workspace_;
    mutable HeadlessDocumentAdapterFactory documents_;
    std::unique_ptr<LiveDocumentAdapterFactory> live_;
};

// Context for a store that could not be opened: only api.describe works (workspace-unavailable
// with `reason` otherwise).
[[nodiscard]] application::ExecutionContext unavailableContext(const QString& reason, const QString& message);

} // namespace zinc::ui
