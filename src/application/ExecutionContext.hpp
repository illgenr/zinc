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

// The UI origin of a request made from a cell (milestone 3). Opaque to the core.
struct Origin {
    QString pageId;
    QString blockHandle;
    quint64 epoch = 0;
    quint64 generation = 0;
};

struct Services {
    WorkspaceStore* workspace = nullptr;          // null: no workspace is open
    DocumentAdapterFactory* documents = nullptr;  // null: content operations are unavailable
    std::function<QString(const QString&)> markdownToHtml;  // pages.export format "html"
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
