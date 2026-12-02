#pragma once

// Wire contract between Zinc and the extension helper (zinc-extension-host).
//
// One run is one request frame on the helper's stdin and one response frame on its stdout.
// A frame is a 4-byte big-endian payload length followed by that many bytes of UTF-8 JSON.
// Everything here is pure: no I/O, no Qt event loop, so both sides and the tests share it.
//
// Helper control frames (both helpers, both modes). After the runtime has started and stdio is
// isolated, and before it reads any request, the helper writes ONE frame
//     {"protocol":1,"op":"ready"}
// If the runtime fails to start it writes the error response ({"protocol":1,"ok":false,
// "error":{code,message}}) instead and exits. A one-shot run whose request has "init":{"path":P}
// (RunRequest::initPath; Gambit helper only) loads the init file P first (see ReplProtocol.hpp
// for what loading means), then writes the progress frame
//     {"protocol":1,"op":"initDone","ok":true|false}
// before the response. If init failed the response is an error with code "init-error" (message
// names the file and carries Gambit's text, "line" is the failing form's line) and the
// extension entry source is NOT evaluated. Without initPath there is no initDone frame. The
// Biwa helper ignores initPath: it writes no initDone frame and runs the entry as usual.
// `ZINC_GAMBIT_NO_INIT=1` in the Gambit helper's environment skips init (initDone ok:true).
// A control frame is any frame accepted by parseHelperControlFrame(); a reader skips them
// (and ONLY them) before the real response, so a response is the first non-control frame.

#include "core/result.hpp"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <QList>

#include <optional>

namespace zinc::extensions {

inline constexpr int kProtocolVersion = 1;  // helper wire format (frames, envelope)
inline constexpr int kApiVersion = 1;       // extension-facing contract (manifest, Scheme API)

// Capabilities a v1 command may declare.
inline const QString kCapSelectionRead = QStringLiteral("selection.read");
inline const QString kCapSelectionReplace = QStringLiteral("selection.replace");
// Declarative UI (plan/desktop-extensions.md, "Declarative UI"): a command may contribute only
// what it declares. Zinc draws every element itself; extension code only returns data.
inline const QString kCapUiToolbar = QStringLiteral("ui.toolbar");        // may be a toolbar button
inline const QString kCapUiContextMenu = QStringLiteral("ui.contextMenu");  // may be a context menu entry
inline const QString kCapUiStatusBar = QStringLiteral("ui.statusBar");    // may return setStatus; owns status items
inline const QString kCapUiPanel = QStringLiteral("ui.panel");            // may return updatePanel; owns panels
inline const QString kCapUiDialog = QStringLiteral("ui.dialog");          // may return showDialog
// Application API capabilities (docs/application-api.md):
inline const QString kCapWorkspaceRead = QStringLiteral("workspace.read");
inline const QString kCapWorkspaceWrite = QStringLiteral("workspace.write");
inline const QString kCapDocumentRead = QStringLiteral("document.read");
inline const QString kCapDocumentWrite = QStringLiteral("document.write");
inline const QString kCapContextRead = QStringLiteral("context.read");
inline const QString kCapUiNavigate = QStringLiteral("ui.navigate");

namespace limits {
// Decoded content limits, in UTF-8 bytes.
inline constexpr qsizetype kMaxSourceBytes = 512 * 1024;
inline constexpr qsizetype kMaxSelectionBytes = 1024 * 1024;
inline constexpr qsizetype kMaxResultTextBytes = 1024 * 1024;
inline constexpr qsizetype kMaxMessageBytes = 4 * 1024;
inline constexpr qsizetype kMaxLogBytes = 16 * 1024;
inline constexpr qsizetype kMaxErrorMessageBytes = 4 * 1024;
// Declarative UI results (src/extensions/UiSchema.hpp). Strings in UTF-8 bytes.
inline constexpr qsizetype kMaxUiIdBytes = 64;
inline constexpr qsizetype kMaxUiTitleBytes = 200;
inline constexpr qsizetype kMaxUiLabelBytes = 200;
inline constexpr qsizetype kMaxUiTextBytes = 64 * 1024;  // text, code and input values
inline constexpr qsizetype kMaxUiCellBytes = 1024;       // list items, table cells, options
inline constexpr qsizetype kMaxStatusTextBytes = 200;
inline constexpr int kMaxDialogElements = 24;
inline constexpr int kMaxDialogButtons = 4;
inline constexpr int kMaxChoiceOptions = 64;
inline constexpr int kMaxPanelElements = 200;
inline constexpr int kMaxListItems = 500;
inline constexpr int kMaxTableColumns = 12;
inline constexpr int kMaxTableRows = 500;
inline constexpr int kMaxEffects = 8;
// Serialized size of one UI result (all its elements together).
inline constexpr qsizetype kMaxUiResultBytes = 256 * 1024;
// Frame limits. JSON escaping can grow text up to six times (\uXXXX), so frames allow it.
inline constexpr qsizetype kMaxRequestFrameBytes = 6 * (kMaxSourceBytes + kMaxSelectionBytes) + 64 * 1024;
inline constexpr qsizetype kMaxResponseFrameBytes = 6 * (kMaxResultTextBytes + kMaxLogBytes) + 64 * 1024;
// Helper stderr is drained separately and kept only up to this size.
inline constexpr qsizetype kMaxDiagnosticsBytes = 64 * 1024;
inline constexpr int kDefaultTimeoutMs = 5000;
inline constexpr int kMaxTimeoutMs = 60000;
// timeoutMs of an eval request that means "no helper deadline" (ReplProtocol.hpp). One-shot
// command requests always need a positive timeout.
inline constexpr int kUnlimitedTimeoutMs = 0;
// Longest init file path, in UTF-8 bytes.
inline constexpr qsizetype kMaxInitPathBytes = 4096;
}  // namespace limits

// Stable error codes. Helper-side codes come back in the response; host-side codes are set
// by ExtensionHostClient when the helper never produced a usable response.
namespace codes {
inline const QString kSyntaxError = QStringLiteral("syntax-error");
inline const QString kSchemeError = QStringLiteral("scheme-error");
inline const QString kUnknownCommand = QStringLiteral("unknown-command");
inline const QString kInvalidResult = QStringLiteral("invalid-result");
inline const QString kCapabilityDenied = QStringLiteral("capability-denied");
inline const QString kUnsupportedApi = QStringLiteral("unsupported-api");
inline const QString kTimeout = QStringLiteral("timeout");
inline const QString kBadRequest = QStringLiteral("bad-request");
inline const QString kRuntimeUnavailable = QStringLiteral("runtime-unavailable");
// Host side
inline const QString kHelperNotFound = QStringLiteral("helper-not-found");
inline const QString kHelperFailed = QStringLiteral("helper-failed");
inline const QString kCancelled = QStringLiteral("cancelled");
inline const QString kProtocolError = QStringLiteral("protocol-error");
inline const QString kMalformedResult = QStringLiteral("malformed-result");
inline const QString kUnauthorizedResult = QStringLiteral("unauthorized-result");
inline const QString kRequestTooLarge = QStringLiteral("request-too-large");
inline const QString kResponseTooLarge = QStringLiteral("response-too-large");
inline const QString kBusy = QStringLiteral("busy");
// Init files (helper side)
inline const QString kInitError = QStringLiteral("init-error");
inline const QString kUnsupported = QStringLiteral("unsupported");
}  // namespace codes

struct ExtensionError {
    QString code;
    QString message;  // diagnostic text; may come from extension code, show as plain text
    QString file;
    int line = 0;

    bool operator==(const ExtensionError&) const = default;
};

// ---- Framing ----------------------------------------------------------------------------

QByteArray encodeFrame(const QByteArray& payload);

enum class FrameStatus { Incomplete, Complete, TooLarge };

struct FrameRead {
    FrameStatus status = FrameStatus::Incomplete;
    QByteArray payload;
    qsizetype consumed = 0;  // bytes of `buffer` the frame used (header + payload)
};

// Reads the first frame in `buffer`. TooLarge as soon as the header announces more than
// `maxPayloadBytes`, before the payload arrives.
FrameRead decodeFrame(const QByteArray& buffer, qsizetype maxPayloadBytes);

// ---- Request ----------------------------------------------------------------------------

struct RunRequest {
    QString packageId;
    QString entry;  // file name for error locations, e.g. "main.scm"
    QString source;
    QString command;  // unqualified command ID within the package
    QStringList capabilities;  // granted and declared; the helper enforces them too
    QJsonObject input;
    int timeoutMs = limits::kDefaultTimeoutMs;
    // Absolute path of the init file to load before the entry source (Gambit helper); empty:
    // none. Serialized as "init":{"path":...} only when set.
    QString initPath;

    bool operator==(const RunRequest&) const = default;
};

// The input object a command receives: its ID plus only the data its capabilities allow.
// `dialog` is the answer to a showDialog this command returned earlier ({button, values}, see
// buildDialogInput()); empty for an ordinary run.
QJsonObject buildCommandInput(const QString& command, const QStringList& capabilities,
                              const QString& selection, const QJsonObject& dialog = {});

QJsonObject requestToJson(const RunRequest& request);
QByteArray serializeRequest(const RunRequest& request);
Result<RunRequest, ExtensionError> parseRequest(const QByteArray& json);

// ---- Response ---------------------------------------------------------------------------

// Message and ReplaceSelection carry `text`. The declarative UI kinds carry their validated
// wire object in `payload` (the same object the helper returned, "kind" included): ShowDialog,
// UpdatePanel and SetStatus. Effects carries {"effects": [payload, ...]}; use resultParts().
enum class ResultKind { Message, ReplaceSelection, ShowDialog, UpdatePanel, SetStatus, Effects };

struct CommandResult {
    ResultKind kind = ResultKind::Message;
    QString text;
    QJsonObject payload;

    bool operator==(const CommandResult&) const = default;
};

struct RunOutcome {
    std::optional<CommandResult> result;  // set iff the run succeeded
    std::optional<ExtensionError> error;  // set iff it failed
    QString log;  // capped display/write output of the command; diagnostics only
    QString diagnostics;  // capped helper stderr; never shown as note content

    bool ok() const { return result.has_value(); }
};

RunOutcome failure(const QString& code, const QString& message);

// Validates a helper response against the protocol and the command's granted capabilities.
// Any malformed, oversized, extra or unauthorized content yields an error outcome with no
// result, so the caller applies zero effects.
RunOutcome parseResponse(const QByteArray& json, const QStringList& grantedCapabilities);

QString resultKindName(ResultKind kind);

// The results `result` stands for: itself, or each of an Effects result's parts, in order.
QList<CommandResult> resultParts(const CommandResult& result);

// ---- Control frames -------------------------------------------------------------------------

enum class HelperControlKind { Ready, InitDone };

struct HelperControlFrame {
    HelperControlKind kind = HelperControlKind::Ready;
    bool ok = true;  // InitDone only: whether the init file loaded without error
    // Ready only: the optional editor-assist ops the helper serves ("complete", "hover"); empty
    // for a helper (or a one-shot run) that offers none.
    QStringList assist;
    // Ready only: the application-API bridge version the helper speaks (ReplProtocol.hpp,
    // "Application API calls"); 0: none.
    int api = 0;

    bool operator==(const HelperControlFrame&) const = default;
};

QByteArray serializeReadyFrame(const QStringList& assist = {}, int api = 0);
QByteArray serializeInitDoneFrame(bool ok);
// The control frame `json` holds, or nullopt when it is anything else (a response, a REPL reply,
// or a control frame with unexpected fields).
std::optional<HelperControlFrame> parseHelperControlFrame(const QByteArray& json);

}  // namespace zinc::extensions
