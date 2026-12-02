#pragma once

// Execution context: supplied by the adapter, never by request JSON (docs/application-api.md
// section 1). Request JSON cannot set or raise anything here.

#include <QSet>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

#include "application/DocumentAdapter.hpp"
#include "application/WorkspaceStore.hpp"

namespace zinc::application {

class OperationRegistry;

namespace capability {
inline const QString kWorkspaceRead = QStringLiteral("workspace.read");
inline const QString kWorkspaceWrite = QStringLiteral("workspace.write");
inline const QString kDocumentRead = QStringLiteral("document.read");
inline const QString kDocumentWrite = QStringLiteral("document.write");
inline const QString kContextRead = QStringLiteral("context.read");
inline const QString kUiNavigate = QStringLiteral("ui.navigate");

// Grant of the legacy CLI adapters and `zinc api` (trusted local user, section 6).
[[nodiscard]] inline QSet<QString> trustedLocalUser() {
    return {kWorkspaceRead, kWorkspaceWrite, kDocumentRead, kDocumentWrite};
}
} // namespace capability

class CancellationToken {
public:
    CancellationToken() : flag_(std::make_shared<std::atomic_bool>(false)) {}
    void cancel() const { flag_->store(true); }
    [[nodiscard]] bool isCancelled() const { return flag_->load(); }

private:
    std::shared_ptr<std::atomic_bool> flag_;
};

// Selection snapshot captured by the host when an editor command starts (docs/application-api.md
// sections 12.27-12.28). Offsets are UTF-16 code units in the target block (BlockEditor) or full
// document (MarkdownEditor).
struct SelectionContext {
    QString anchorId;  // block ID in BlockEditor; empty in MarkdownEditor
    QString text;      // selected text
    int start = 0;     // UTF-16 start offset
    int end = 0;       // UTF-16 end offset
    bool editable = false;
};

// The UI origin of a request made from a cell or extension command (milestone 3 / 5). Opaque to the core.
struct Origin {
    QString pageId;
    QString blockHandle;
    quint64 epoch = 0;
    quint64 generation = 0;
    std::optional<SelectionContext> selection;
};

struct Services {
    WorkspaceStore* workspace = nullptr;          // null: no workspace is open
    DocumentAdapterFactory* documents = nullptr;  // null: content operations are unavailable
    std::function<QString(const QString&)> markdownToHtml;  // pages.export format "html"
    std::function<ApiResult<bool>(const QString& pageId, bool newTab)> openPage;  // pages.open (requiresUi)
    QString applicationVersion;
    QString mode = QStringLiteral("headless");    // "headless" | "live"
    bool hasUi = false;                           // a live UI instance owns the workspace
    // Why `workspace` is null (reported by workspace-unavailable): reason id and English message.
    QString unavailableReason = QStringLiteral("none-open");
    QString unavailableMessage;
};

struct ExecutionContext {
    Services services;
    QSet<QString> capabilities;
    CancellationToken cancellation;
    std::optional<Origin> origin;
    // true: no API transport limit applies (legacy CLI and console adapters keep their output unchanged).
    bool unbounded = false;
    QString caller = QStringLiteral("local");
    const OperationRegistry* registry = nullptr;  // set by the dispatcher
};

} // namespace zinc::application
