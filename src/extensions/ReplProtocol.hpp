#pragma once

// Wire contract for the helper's REPL mode (`zinc-extension-host --repl`), used by the Scheme
// REPL cells of the block editor (plan/scheme-repl.md).
//
// The helper keeps one Scheme engine alive for its lifetime, so definitions survive successive
// evaluations. The app writes one eval request frame per submission and waits for its reply
// before sending the next; frames use the one-shot protocol's framing (ExtensionProtocol.hpp).
// A timeout ends the session: the helper replies with code "timeout" and exits. Closing the
// helper's stdin ends it too.
//
// Session start (all frames after the helper's own, see also ExtensionProtocol.hpp):
//   helper -> app, once, before it reads anything:  {"protocol":1,"op":"ready"}
//   or, when the runtime could not start, {"protocol":1,"ok":false,"error":{code,message}}
//   and the helper exits. The app starts its evaluation deadlines only after "ready" (and after
//   the init reply, when it sent init).
//
// Init (Gambit helper only; the Biwa helper replies with error code "unsupported"). The app
// sends it at most once, before the first eval:
//   {"protocol":1,"op":"init","id":N,"path":"/abs/init.scm"}
//   -> {"protocol":1,"op":"init","id":N,"ok":true|false,"output":"...",
//       "error":{"code":"init-error","message":"...","line":N}?, "truncated":bool?}
// The helper reads the file, then reads and evaluates each form in the session's interaction
// environment exactly like cell source (same reader, source lines tracked), with no helper-side
// deadline. A missing file, or ZINC_GAMBIT_NO_INIT=1 in the helper's environment, is ok:true with
// empty output. A file over limits::kMaxSourceBytes, an unreadable file, a syntax error (no form
// of the file is evaluated then) or an exception while evaluating a form is ok:false with code
// "init-error"; the message names the path and carries Gambit's text, `line` is the failing
// form's line. Definitions made before the failing form are kept and the session continues:
// the next eval works. The reply is not a plain eval reply (it carries "op"), so use
// parseReplInitReply, not parseReplReply.
//
// Assist (editor completion and hover; plan/language-providers.md, milestone 4). Optional: the
// ready frame lists the ops a helper supports in "assist" (["complete","hover"]); an app never
// sends one that is not listed. They are only sent to a session that is started and idle, and
// never evaluate anything:
//   {"protocol":1,"op":"complete"|"hover","id":N,"source":"...","cursor":N}
//   -> {"protocol":1,"op":"complete","id":N,"ok":true,"items":[{label,detail?,documentation?,
//       insertText?,start?,end?}]}
//      {"protocol":1,"op":"hover","id":N,"ok":true,"contents"?:"...","start"?:N,"end"?:N}
//      {"protocol":1,"op":"complete"|"hover","id":N,"ok":false,"error":{code,message}}
// `cursor` is a UTF-16 offset into `source`. The helper lists only the bindings the session itself
// defined (the built-in names are the app's static catalogue); it reads names and kinds from the
// interpreter's environment and never calls a procedure or prints a value. A failed assist is not a
// session error. Offsets in replies default to the identifier around the cursor.
//
// Application API calls (plan/application-api.md, milestone 3). Optional: the ready frame carries
// "api":1 when the helper can make them (the Gambit helper; Biwa, older helpers and adapters do
// not, and keep evaluating exactly as before). While an eval is running the helper may send ONE
// request and then waits for its reply before sending another (it serializes its own threads):
//   helper -> app: {"protocol":1,"op":"apiRequest","apiId":N,"method":"blocks.insert","params":{...}}
//   app -> helper: {"protocol":1,"op":"apiReply","apiId":N,"ok":true,"result":{...}}
//                  {"protocol":1,"op":"apiReply","apiId":N,"ok":false,"error":{code,message,details?}}
// `apiId` is the helper's own counter and has nothing to do with eval or assist IDs (`id`); the
// reply echoes it and the helper drops a reply that is not for its outstanding call. Request and
// reply carry no envelope: the app adds apiVersion, request ID and workspace, and it decides the
// origin and the capabilities from what it captured when the evaluation started, never from the
// frame. The app answers permission-denied outside an evaluation or when the session has no
// grant, and document-busy when a second request arrives before the first was answered.
// Frames are bounded by limits::kMaxReplApiFrameBytes. Nothing of this is ever printed: the
// frames use the private channel descriptors only.
//
// Request: {"protocol":1, "op":"eval", "id":N, "source":"...", "timeoutMs":N}
// timeoutMs 0 (limits::kUnlimitedTimeoutMs) means no helper deadline (both helpers); a positive
// value is clamped to 1..limits::kMaxTimeoutMs and ends the session when it passes.
// Reply:   {"protocol":1, "id":N, "ok":true,  "output":"...", "value":"..."?, "truncated":bool?}
//          {"protocol":1, "id":N, "ok":false, "output":"...", "error":{code, message, line?},
//           "truncated":bool?}
// `output` is what display/write printed during the evaluation; `value` is the written final
// value, absent when it is unspecified (e.g. after `define`). `truncated` marks output or value
// cut at its limit.

#include "core/result.hpp"
#include "extensions/EditorAssist.hpp"
#include "extensions/ExtensionProtocol.hpp"

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <functional>
#include <optional>
#include <variant>

namespace zinc::extensions {

namespace limits {
inline constexpr qsizetype kMaxReplSourceBytes = 64 * 1024;
inline constexpr qsizetype kMaxReplOutputBytes = 16 * 1024;
inline constexpr qsizetype kMaxReplValueBytes = 16 * 1024;
inline constexpr qsizetype kMaxReplRequestFrameBytes = 6 * kMaxReplSourceBytes + 4 * 1024;
inline constexpr qsizetype kMaxReplReplyFrameBytes =
    6 * (kMaxReplOutputBytes + kMaxReplValueBytes + kMaxErrorMessageBytes) + 4 * 1024;
inline constexpr int kDefaultReplTimeoutMs = 10000;
// Application API frames: the API's own 8 MiB frame limit plus the wrapper.
inline constexpr qsizetype kMaxReplApiFrameBytes = 8 * 1024 * 1024 + 4 * 1024;
inline constexpr int kReplApiVersion = 1;  // value of the ready frame's "api" field
}  // namespace limits

struct ReplRequest {
    quint64 id = 0;
    QString source;
    int timeoutMs = limits::kDefaultReplTimeoutMs;

    bool operator==(const ReplRequest&) const = default;
};

struct ReplInitRequest {
    quint64 id = 0;
    QString path;

    bool operator==(const ReplInitRequest&) const = default;
};

struct ReplInitReply {
    quint64 id = 0;
    QString output;
    std::optional<ExtensionError> error;  // set iff init failed (code "init-error")
    bool truncated = false;

    bool ok() const { return !error.has_value(); }
    bool operator==(const ReplInitReply&) const = default;
};

struct ReplReply {
    quint64 id = 0;
    QString output;
    std::optional<QString> value;          // success only; absent when unspecified
    std::optional<ExtensionError> error;   // set iff the evaluation failed
    bool truncated = false;

    bool ok() const { return !error.has_value(); }
    bool operator==(const ReplReply&) const = default;
};

QByteArray serializeReplRequest(const ReplRequest& request);
Result<ReplRequest, ExtensionError> parseReplRequest(const QByteArray& json);

struct ReplAssistRequest {
    quint64 id = 0;
    AssistKind kind = AssistKind::Complete;
    QString source;
    int cursor = 0;

    bool operator==(const ReplAssistRequest&) const = default;
};

struct ReplAssistReply {
    AssistKind kind = AssistKind::Complete;
    AssistWireReply wire;
    std::optional<ExtensionError> error;  // set iff the assist failed

    bool ok() const { return !error.has_value(); }
};

namespace limits {
inline constexpr qsizetype kMaxReplAssistReplyFrameBytes = 512 * 1024;
}

QByteArray serializeReplAssistRequest(const ReplAssistRequest& request);
QByteArray serializeReplAssistReply(const ReplAssistReply& reply);
Result<ReplAssistReply, ExtensionError> parseReplAssistReply(const QByteArray& json);
// The op names of the assist capabilities a ready frame lists.
inline const QString kAssistOpComplete = QStringLiteral("complete");
inline const QString kAssistOpHover = QStringLiteral("hover");
QString assistOpName(AssistKind kind);

struct ReplApiRequest {
    quint64 apiId = 0;
    QString method;
    QJsonObject params;

    bool operator==(const ReplApiRequest&) const = default;
};

struct ReplApiReply {
    quint64 apiId = 0;
    bool ok = false;
    QJsonObject result;  // ok
    QJsonObject error;   // !ok: {code, message, details?}

    bool operator==(const ReplApiReply&) const = default;
};

QByteArray serializeReplApiRequest(const ReplApiRequest& request);
Result<ReplApiRequest, ExtensionError> parseReplApiRequest(const QByteArray& json);
QByteArray serializeReplApiReply(const ReplApiReply& reply);
Result<ReplApiReply, ExtensionError> parseReplApiReply(const QByteArray& json);
// True when `json` is an object whose "op" is "apiRequest" (one parse; false for anything else).
bool isReplApiRequest(const QByteArray& json);

// App-side types for handling application API calls from a helper (REPL session or one-shot command).
struct ApiCall {
    quint64 apiId = 0;
    QString method;
    QJsonObject params;
    quint64 generation = 0;           // the helper start (REPL) or run ID (one-shot) that made it
    quint64 evalId = 0;               // the evaluation (REPL) or run ID (one-shot) it was made in
    std::function<bool()> cancelled;  // true once the answer would be dropped
};

struct ApiAnswer {
    bool ok = false;
    QJsonObject result;  // ok
    QJsonObject error;   // !ok: {code, message, details?}
};

using ApiCompletion = std::function<void(const ApiAnswer&)>;
// Runs on the client's/session's thread, for one call at a time. Answers (once) now or later.
using ApiHandler = std::function<void(const ApiCall&, ApiCompletion)>;

// An inbound request of any op. parseReplRequest accepts "eval" only. An apiReply can only
// answer a call the helper made; the helper reads it itself, so a stray one is ignored there.
using ReplMessage = std::variant<ReplRequest, ReplInitRequest, ReplAssistRequest, ReplApiReply>;
Result<ReplMessage, ExtensionError> parseReplMessage(const QByteArray& json);

QByteArray serializeReplInitRequest(const ReplInitRequest& request);
QByteArray serializeReplInitReply(const ReplInitReply& reply);
Result<ReplInitReply, ExtensionError> parseReplInitReply(const QByteArray& json);

QByteArray serializeReplReply(const ReplReply& reply);
// Validates a helper reply. Malformed, oversized or extra content is an error (kMalformedResult
// or kProtocolError); the caller then treats the session as broken.
Result<ReplReply, ExtensionError> parseReplReply(const QByteArray& json);

}  // namespace zinc::extensions
