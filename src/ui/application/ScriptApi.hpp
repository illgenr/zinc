#pragma once

// The application API as seen by Scheme cells (docs/application-api.md section 13, plan milestone 3).
// In process, no IPC: one call is built into an envelope here, from the origin the host captured
// when Run started, and run through the same Dispatcher as `zinc api` and the IPC server. Request
// JSON from the helper only supplies method and params; the workspace, the origin, the capabilities
// and the request ID come from this side, so a cell cannot name another origin or raise its grant.
// GUI thread only (the dispatcher touches live editors).

#include <QJsonObject>
#include <QSet>
#include <QString>

#include <functional>

#include "application/Envelope.hpp"
#include "application/ExecutionContext.hpp"

namespace zinc::application {
class RequestLedger;
}

namespace zinc::ui {

// What the host captured when a cell's Run or extension command started. Never taken from helper frames.
struct ScriptOrigin {
    QString workspace;     // workspace token at Run
    QString pageId;        // the page the cell's editor holds
    QString blockHandle;   // the cell's block handle at Run (empty: the cell has no live document)
    quint64 epoch = 0;     // from the handle
    quint64 generation = 0;  // the helper start (SchemeReplSession::generation())
    std::optional<application::SelectionContext> selection;  // captured editor selection (extension commands)
};

class ScriptApi {
public:
    using ContextProvider = std::function<application::ExecutionContext()>;

    // The services the process answers cell calls with (the GUI's DataStoreServices); null clears.
    static void setContextProvider(ContextProvider provider);
    [[nodiscard]] static bool available();
    // Token of the workspace open now, empty when none.
    [[nodiscard]] static QString workspaceToken();

    // The grant of an interactive Scheme cell (Gambit or Biwa): reads and document writes, plus
    // its own context. No structural workspace writes (create/delete notebooks and pages): those
    // stay behind an explicit host grant.
    [[nodiscard]] static QSet<QString> gambitCellCapabilities();
    [[nodiscard]] static QSet<QString> biwaCellCapabilities();
    // The Application API capabilities declared in an extension command's manifest (intersected
    // with the known Application API capabilities).
    [[nodiscard]] static QSet<QString> extensionCapabilitiesFor(const QStringList& declaredCapabilities);

    // Runs one call. `ledger` is the evaluation's (duplicate request IDs are per evaluation);
    // `callId` makes the request ID unique within it. A stale origin (another workspace, none open)
    // answers stale-target without dispatching.
    [[nodiscard]] static application::ResponseEnvelope call(
        const ScriptOrigin& origin, application::RequestLedger& ledger, quint64 evalId,
        quint64 callId, const QString& method, const QJsonObject& params, bool cancelled,
        const QSet<QString>& capabilities = gambitCellCapabilities(),
        const QString& caller = QStringLiteral("gambit-cell"));
};

} // namespace zinc::ui
