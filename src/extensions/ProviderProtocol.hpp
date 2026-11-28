#pragma once

// Provider protocol v1 (docs/repl-provider-protocol.md): the contract between Zinc and an
// external REPL adapter process declared by a package's "contributes.repls". Pure codec: no I/O.
//
// Frames are the ones every Zinc helper uses (ExtensionProtocol.hpp: 4-byte big-endian length,
// then UTF-8 JSON; adapter stdout carries frames only, stderr is diagnostics). One adapter
// process serves one cell and evaluates one request at a time.
//
//   adapter -> Zinc, first, unprompted:
//     {"op":"hello","protocol":1,"provider":"python","operations":["eval"],
//      "limits":{"maxCodeBytes":65536}?, "adapter":"zinc-python 0.1"?}
//   Zinc -> adapter, once per submission, only after hello:
//     {"op":"eval","id":N,"code":"..."}
//   adapter -> Zinc, one per eval, with the same id:
//     {"op":"result","id":N,"output":"..."?,"value":"..."?,"error":{"message":"...","line":N?}?,
//      "truncated":bool?}
//
// Optional assist operations (milestone 4), advertised in hello.operations as "complete" and
// "hover", sent only to a started, idle adapter:
//   Zinc -> adapter: {"op":"complete","id":N,"code":"...","cursor":N}
//                    {"op":"hover","id":N,"code":"...","cursor":N}
//   adapter -> Zinc: {"op":"completions","id":N,"items":[{label,detail?,documentation?,insertText?,
//                      start?,end?}]}
//                    {"op":"hover","id":N,"contents":"...","start"?:N,"end"?:N}   (no contents: nothing)
//                    either with "error":{"message":"..."} instead when it cannot answer
// `cursor`, `start` and `end` are UTF-16 code unit offsets into `code`. Ranges default to the
// identifier around the cursor. A malformed or invalid assist reply is dropped; it does not end
// the session.
//
// Strict: unknown fields, wrong types, a reply without a pending eval, or an id that does not
// match are protocol errors that end the session. A "result" has an "error" or a "value", never
// both. Output and value longer than the limits below are cut by Zinc and flagged truncated.

#include "core/result.hpp"
#include "extensions/ExtensionProtocol.hpp"
#include "extensions/ReplProtocol.hpp"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <optional>

namespace zinc::extensions {

inline constexpr int kProviderProtocolVersion = 1;

namespace limits {
// A result frame larger than this ends the session (it announces more than any limit allows once
// JSON escaping is counted). Within it, output and value are truncated, not rejected.
inline constexpr qsizetype kMaxProviderFrameBytes = 1024 * 1024;
inline constexpr qsizetype kMaxProviderCodeBytes = kMaxReplSourceBytes;
inline constexpr qsizetype kMaxProviderOutputBytes = kMaxReplOutputBytes;
inline constexpr qsizetype kMaxProviderValueBytes = kMaxReplValueBytes;
inline constexpr int kMaxProviderOperations = 16;
// Time the adapter has to send hello after it starts.
inline constexpr int kProviderHelloTimeoutMs = 10000;
}  // namespace limits

namespace codes {
// An adapter evaluation that failed (not a session failure): a traceback, a syntax error.
inline const QString kEvalError = QStringLiteral("eval-error");
// The adapter speaks another provider protocol major.
inline const QString kUnsupportedProtocol = QStringLiteral("unsupported-protocol");
}  // namespace codes

struct ProviderHello {
    int protocol = kProviderProtocolVersion;
    QString provider;       // the provider ID from the manifest
    QStringList operations; // always contains "eval"
    std::optional<qsizetype> maxCodeBytes;  // the longest code string the adapter accepts
    QString adapter;        // free-form name and version, diagnostics only

    bool operator==(const ProviderHello&) const = default;
};

struct ProviderEval {
    quint64 id = 0;
    QString code;

    bool operator==(const ProviderEval&) const = default;
};

QByteArray serializeProviderHello(const ProviderHello& hello);
// Validates a hello. `expectedProvider` (the manifest's provider ID, when non-empty) must match.
// A protocol major other than 1 is kUnsupportedProtocol; anything else malformed is kProtocolError.
Result<ProviderHello, ExtensionError> parseProviderHello(const QByteArray& json,
                                                         const QString& expectedProvider);

QByteArray serializeProviderEval(const ProviderEval& request);
Result<ProviderEval, ExtensionError> parseProviderEval(const QByteArray& json);

QByteArray serializeProviderResult(const ReplReply& reply);

// The "op" of a frame, or empty when it is not a JSON object with a string op.
QString providerFrameOp(const QByteArray& json);

QByteArray serializeProviderAssist(const ReplAssistRequest& request);
Result<ReplAssistRequest, ExtensionError> parseProviderAssist(const QByteArray& json);
QByteArray serializeProviderAssistReply(const ReplAssistReply& reply);
// A "completions" or "hover" frame. Malformed content is kMalformedResult.
Result<ReplAssistReply, ExtensionError> parseProviderAssistReply(const QByteArray& json);
// Validates a result and bounds it: output and value are cut to their limits (truncated is set),
// the error message to kMaxErrorMessageBytes. A failed evaluation carries code kEvalError.
// Malformed content is kMalformedResult.
Result<ReplReply, ExtensionError> parseProviderResult(const QByteArray& json);

// The first `maxBytes` bytes of `text` as UTF-8, never splitting a character.
QString truncateUtf8(const QString& text, qsizetype maxBytes, bool* cut = nullptr);

}  // namespace zinc::extensions
