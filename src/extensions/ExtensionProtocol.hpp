#pragma once

// Wire contract between Zinc and the extension helper (zinc-extension-host).
//
// One run is one request frame on the helper's stdin and one response frame on its stdout.
// A frame is a 4-byte big-endian payload length followed by that many bytes of UTF-8 JSON.
// Everything here is pure: no I/O, no Qt event loop, so both sides and the tests share it.

#include "core/result.hpp"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <optional>

namespace zinc::extensions {

inline constexpr int kProtocolVersion = 1;  // helper wire format (frames, envelope)
inline constexpr int kApiVersion = 1;       // extension-facing contract (manifest, Scheme API)

// Capabilities a v1 command may declare.
inline const QString kCapSelectionRead = QStringLiteral("selection.read");
inline const QString kCapSelectionReplace = QStringLiteral("selection.replace");

namespace limits {
// Decoded content limits, in UTF-8 bytes.
inline constexpr qsizetype kMaxSourceBytes = 512 * 1024;
inline constexpr qsizetype kMaxSelectionBytes = 1024 * 1024;
inline constexpr qsizetype kMaxResultTextBytes = 1024 * 1024;
inline constexpr qsizetype kMaxMessageBytes = 4 * 1024;
inline constexpr qsizetype kMaxLogBytes = 16 * 1024;
inline constexpr qsizetype kMaxErrorMessageBytes = 4 * 1024;
// Frame limits. JSON escaping can grow text up to six times (\uXXXX), so frames allow it.
inline constexpr qsizetype kMaxRequestFrameBytes = 6 * (kMaxSourceBytes + kMaxSelectionBytes) + 64 * 1024;
inline constexpr qsizetype kMaxResponseFrameBytes = 6 * (kMaxResultTextBytes + kMaxLogBytes) + 64 * 1024;
// Helper stderr is drained separately and kept only up to this size.
inline constexpr qsizetype kMaxDiagnosticsBytes = 64 * 1024;
inline constexpr int kDefaultTimeoutMs = 5000;
inline constexpr int kMaxTimeoutMs = 60000;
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

    bool operator==(const RunRequest&) const = default;
};

// The input object a command receives: its ID plus only the data its capabilities allow.
QJsonObject buildCommandInput(const QString& command, const QStringList& capabilities,
                              const QString& selection);

QJsonObject requestToJson(const RunRequest& request);
QByteArray serializeRequest(const RunRequest& request);
Result<RunRequest, ExtensionError> parseRequest(const QByteArray& json);

// ---- Response ---------------------------------------------------------------------------

enum class ResultKind { Message, ReplaceSelection };

struct CommandResult {
    ResultKind kind = ResultKind::Message;
    QString text;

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

}  // namespace zinc::extensions
