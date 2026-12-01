#pragma once

// The one place that knows which editors hold a page (docs/application-api-ownership.md section 3).
// One LiveDocumentEndpoint per BlockEditor or MarkdownEditor instance that has a page loaded,
// registered by its EditorDocumentBridge at the start of loadPage() and unregistered on clearPage()
// or destruction. GUI thread only. The edit rule it exists for: if any endpoint is registered for a
// page, an API edit goes through an endpoint and never to DataStore.

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>

#include "application/ApiError.hpp"
#include "application/Authority.hpp"
#include "application/BlockHandle.hpp"
#include "application/DocumentAdapter.hpp"

namespace zinc::ui {

// What an editor offers the application API. Implemented by EditorDocumentBridge; tests may fake it.
class LiveDocumentEndpoint : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;

    [[nodiscard]] virtual application::EndpointInfo info() const = 0;
    // The text the document would persist right now: its saved baseline when clean, its current
    // serialization when dirty (ownership doc section 4).
    [[nodiscard]] virtual QString currentMarkdown() const = 0;
    [[nodiscard]] virtual QString baselineMarkdown() const = 0;
    // Epoch (block mode: BlockModel::epoch; Markdown mode: counts text loads) and, in Markdown mode, the
    // exact text state; both feed block-handle resolution.
    [[nodiscard]] virtual quint64 epoch() const = 0;
    [[nodiscard]] virtual quint64 textSeq() const = 0;
    [[nodiscard]] virtual bool hasBlock(const QString& blockId) const = 0;

    // Inserts the blocks right after the block the (already validated) handle names, as one undo step
    // through the editor's own edit path and without touching focus, caret, scroll or tabs. Returns the
    // new blocks' handles, or an error with no effect (unsupported-operation when the Markdown splice
    // cannot be placed exactly).
    [[nodiscard]] virtual application::ApiResult<QList<application::InsertedBlock>> insertAfter(
        const application::BlockHandle& target, const QList<application::BlockSpec>& blocks) = 0;

    // A clean endpoint that is behind storage adopts it (may bump the epoch). Dirty endpoints do nothing.
    virtual void syncFromStorage() = 0;
    // The editor's own save. False when it failed (the edit stays applied and dirty).
    [[nodiscard]] virtual bool flush() = 0;
};

class LiveDocumentRegistry : public QObject {
    Q_OBJECT
public:
    // One registry per process: all editors of all windows share one workspace (ownership doc 1.1).
    static LiveDocumentRegistry& instance();

    struct Registration {
        QString id;  // 12 hex characters, random, never reused
        int order = 0;
    };

    Registration registerEndpoint(LiveDocumentEndpoint* endpoint);
    void unregisterEndpoint(LiveDocumentEndpoint* endpoint);
    // Workspace change: forget every endpoint (the editors are being destroyed with their caches).
    Q_INVOKABLE void clear();

    [[nodiscard]] QList<LiveDocumentEndpoint*> endpointsFor(const QString& pageId) const;
    [[nodiscard]] LiveDocumentEndpoint* find(const QString& registrationId) const;
    [[nodiscard]] int endpointCount() const { return static_cast<int>(endpoints_.size()); }

    // Guard against writing around a live editor: a headless edit holds a claim on the page for its
    // duration; registering an editor for a claimed page is a bug (counted, warned about, still registered).
    class HeadlessClaim {
    public:
        HeadlessClaim() = default;
        HeadlessClaim(LiveDocumentRegistry* registry, QString pageId);
        HeadlessClaim(HeadlessClaim&& other) noexcept;
        HeadlessClaim& operator=(HeadlessClaim&& other) noexcept;
        HeadlessClaim(const HeadlessClaim&) = delete;
        HeadlessClaim& operator=(const HeadlessClaim&) = delete;
        ~HeadlessClaim();

    private:
        void release();
        QPointer<LiveDocumentRegistry> registry_;
        QString pageId_;
    };
    [[nodiscard]] HeadlessClaim claimHeadless(const QString& pageId);
    [[nodiscard]] int claimViolations() const { return claimViolations_; }

signals:
    void changed(const QString& pageId);

private:
    struct Entry {
        QPointer<LiveDocumentEndpoint> endpoint;
        QString id;
        int order = 0;
    };
    std::vector<Entry> endpoints_;
    QSet<QString> claims_;
    int nextOrder_ = 0;
    int claimViolations_ = 0;
};

} // namespace zinc::ui
