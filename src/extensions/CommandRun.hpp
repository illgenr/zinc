#pragma once

// Pure helpers for running one installed extension command from a Zinc entry point (menus
// today; toolbar buttons and panels later). No I/O, no Qt event loop, no UI: callers capture
// a CommandTarget before the menu takes focus, build the request here, and ask decideOutcome()
// what to do with the helper's answer. Every user-facing string is composed by the caller
// from the Disposition, so translation stays in the UI layer.

#include "extensions/ExtensionProtocol.hpp"
#include "extensions/ExtensionRuntime.hpp"

#include <QString>
#include <QStringList>

#include <QJsonObject>
#include <QList>

#include <optional>

namespace zinc::extensions {

// One command of an installed, valid package, as listed by the registry.
struct CommandSpec {
    QString packageId;
    QString packageName;
    QString commandId;
    QString title;
    QString entry;       // entry file name, e.g. "main.scm"
    QString folderPath;  // absolute package folder
    QStringList capabilities;
    SchemeRuntimeKind runtime = SchemeRuntimeKind::Biwa;
    // What the package declares, for checking UI results: its panel IDs, status item IDs and
    // command IDs (a panel button may only run a command of the same package).
    QStringList panelIds;
    QStringList statusIds;
    QStringList commandIds;

    bool allows(const QString& capability) const { return capabilities.contains(capability); }
    bool operator==(const CommandSpec&) const = default;
};

// What an editor captured when the command was invoked, before any menu took focus.
struct CommandTarget {
    QString pageId;
    QString anchorId;  // block ID in the block editor; empty in the Markdown editor
    QString text;      // selected text (may be empty: a caret)
    int start = 0;     // selection range in the editor's own text
    int end = 0;
    bool editable = false;  // an ordinary, writable page
    int generation = 0;     // editor's content generation (bumped on page load / reload)

    bool operator==(const CommandTarget&) const = default;
};

// The same editor, asked again when the result arrives.
struct LiveTarget {
    QString pageId;
    QString anchorId;
    QString textAtRange;  // text now at [captured.start, captured.end)
    int selectionStart = 0;  // caret/selection start now
    bool editable = false;
    int generation = 0;

    bool operator==(const LiveTarget&) const = default;
};

// Per-run deadline: Gambit commands always have 10 s, Biwa uses the protocol default.
int commandTimeoutMs(SchemeRuntimeKind runtime);

// The request for `spec` over `source` (the entry file's text). The selection is sent only
// when the command declares selection.read. `dialog` is the answer to this command's own earlier
// showDialog (buildDialogInput()), empty for an ordinary run.
RunRequest buildCommandRequest(const CommandSpec& spec, const QString& source,
                               const QString& selection, const QString& initPath = {},
                               const QJsonObject& dialog = {});

enum class StaleReason { Fresh, PageChanged, EditorReloaded, SelectionChanged, NotWritable };

// Whether a replacement computed for `captured` may still be applied to `live`.
StaleReason checkTarget(const CommandTarget& captured, const LiveTarget& live);
QString staleReasonId(StaleReason reason);  // "fresh", "page-changed", ...

enum class DispositionKind {
    ShowMessage,      // plain text for the user
    ApplyReplace,     // replace the captured range with `text`
    ShowDialog,       // payload: the validated showDialog result
    UpdatePanel,      // payload: the validated updatePanel result (the package's own panel)
    SetStatus,        // payload: the validated setStatus result (the package's own item)
    Dropped,          // cancelled: show nothing, change nothing
    Failed,           // error code/message, zero effects
};

struct Disposition {
    DispositionKind kind = DispositionKind::Dropped;
    QString text;   // message or replacement
    QString code;   // Failed: stable error code
    QString detail;  // Failed: diagnostic message from the helper (plain text)
    QJsonObject payload;  // ShowDialog, UpdatePanel, SetStatus

    bool operator==(const Disposition&) const = default;
};

// What to do with a finished run. A replaceSelection result needs selection.replace, a
// writable captured target and no staleness; anything else is Failed with
// kUnauthorizedResult. Staleness itself is decided later by checkTarget(), because it depends
// on the editor's state when the result is applied.
Disposition decideOutcome(const RunOutcome& outcome, const CommandSpec& spec,
                          const CommandTarget& captured);

// Every effect of a finished run, in order (one for a plain result, several for "effects"). All
// or nothing: when any effect is not allowed (a panel, status item or button command the package
// does not declare; a capability the command lacks) the answer is the single Failed disposition.
QList<Disposition> decideAll(const RunOutcome& outcome, const CommandSpec& spec,
                             const CommandTarget& captured);

}  // namespace zinc::extensions
