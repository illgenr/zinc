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
// Request: {"protocol":1, "op":"eval", "id":N, "source":"...", "timeoutMs":N}
// Reply:   {"protocol":1, "id":N, "ok":true,  "output":"...", "value":"..."?, "truncated":bool?}
//          {"protocol":1, "id":N, "ok":false, "output":"...", "error":{code, message, line?},
//           "truncated":bool?}
// `output` is what display/write printed during the evaluation; `value` is the written final
// value, absent when it is unspecified (e.g. after `define`). `truncated` marks output or value
// cut at its limit.

#include "core/result.hpp"
#include "extensions/ExtensionProtocol.hpp"

#include <QByteArray>
#include <QString>

#include <optional>

namespace zinc::extensions {

namespace limits {
inline constexpr qsizetype kMaxReplSourceBytes = 64 * 1024;
inline constexpr qsizetype kMaxReplOutputBytes = 16 * 1024;
inline constexpr qsizetype kMaxReplValueBytes = 16 * 1024;
inline constexpr qsizetype kMaxReplRequestFrameBytes = 6 * kMaxReplSourceBytes + 4 * 1024;
inline constexpr qsizetype kMaxReplReplyFrameBytes =
    6 * (kMaxReplOutputBytes + kMaxReplValueBytes + kMaxErrorMessageBytes) + 4 * 1024;
inline constexpr int kDefaultReplTimeoutMs = 10000;
}  // namespace limits

struct ReplRequest {
    quint64 id = 0;
    QString source;
    int timeoutMs = limits::kDefaultReplTimeoutMs;

    bool operator==(const ReplRequest&) const = default;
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

QByteArray serializeReplReply(const ReplReply& reply);
// Validates a helper reply. Malformed, oversized or extra content is an error (kMalformedResult
// or kProtocolError); the caller then treats the session as broken.
Result<ReplReply, ExtensionError> parseReplReply(const QByteArray& json);

}  // namespace zinc::extensions
