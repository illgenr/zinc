#pragma once

// Language service protocol v1 (docs/language-service-protocol.md, plan/language-providers.md
// milestone 5): the contract between Zinc and a long-lived helper process contributed by a
// package's "contributes.languageServices". It answers completion and hover for REPL cells of the
// fences the manifest names and never evaluates anything. Pure codec: no I/O.
//
// Frames are the ones every Zinc helper uses (ExtensionProtocol.hpp). One process serves every
// cell of every window, so queries carry a `doc` (an opaque, stable id of one cell) and replies
// are correlated by `id`.
//
//   service -> Zinc, first:
//     {"op":"hello","protocol":1,"service":"scheme-lsp","operations":["complete","hover"],
//      "limits":{"maxCodeBytes":262144}?, "adapter":"zinc-gambit-lsp 0.1.0"?}
//   Zinc -> service (no reply): {"op":"close","doc":"..."}  {"op":"shutdown"}
//   Zinc -> service (reply required, same id):
//     {"op":"complete","id":12,"doc":"...","fence":"zinc-repl-gambit","code":"...","cursor":28}
//     {"op":"hover", ...same fields...}
//   service -> Zinc: the provider protocol's assist replies ("completions" / "hover", optional
//     "error":{"message"}), see ProviderProtocol.hpp.

#include "core/result.hpp"
#include "extensions/EditorAssist.hpp"
#include "extensions/ExtensionProtocol.hpp"
#include "extensions/ProviderProtocol.hpp"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <optional>

namespace zinc::extensions {

inline constexpr int kServiceProtocolVersion = 1;

namespace limits {
inline constexpr qsizetype kMaxServiceFrameBytes = 1024 * 1024;
inline constexpr qsizetype kMaxServiceStderrBytes = 64 * 1024;
inline constexpr int kServiceHelloTimeoutMs = 15000;
inline constexpr int kServiceIdleTimeoutMs = 10 * 60 * 1000;
inline constexpr int kServiceQueryTimeoutMs = 5000;
inline constexpr int kServiceShutdownGraceMs = 1000;
inline constexpr int kServiceMaxInFlight = 4;
inline constexpr int kServiceMaxMalformedInRow = 5;
inline constexpr int kServiceMaxStarts = 3;
inline constexpr int kServiceRestartWindowMs = 5 * 60 * 1000;
inline constexpr int kServiceDocIdMaxChars = 64;
}  // namespace limits

struct ServiceHello {
    int protocol = kServiceProtocolVersion;
    QString service;         // the manifest's service ID
    QStringList operations;  // non-empty subset of "complete", "hover"
    std::optional<qsizetype> maxCodeBytes;
    QString adapter;         // free-form, diagnostics only

    bool offers(AssistKind kind) const;
    bool operator==(const ServiceHello&) const = default;
};

QByteArray serializeServiceHello(const ServiceHello& hello);
// `expectedService` (the manifest's service ID, when non-empty) must match. A protocol major other
// than 1 is kUnsupportedProtocol, anything else malformed kProtocolError. Unknown operation names
// are ignored; none left is an error.
Result<ServiceHello, ExtensionError> parseServiceHello(const QByteArray& json, const QString& expectedService);

struct ServiceQuery {
    quint64 id = 0;
    AssistKind kind = AssistKind::Complete;
    QString doc;
    QString fence;
    QString code;
    int cursor = 0;

    bool operator==(const ServiceQuery&) const = default;
};

QByteArray serializeServiceQuery(const ServiceQuery& query);
Result<ServiceQuery, ExtensionError> parseServiceQuery(const QByteArray& json);  // for fixtures and tests
QByteArray serializeServiceClose(const QString& doc);
QByteArray serializeServiceShutdown();

// "[A-Za-z0-9_-]{1,64}"
bool isValidServiceDocId(const QString& doc);
// The doc ID of one cell: 32 hex characters of SHA-256 over "<ownerKey>|<blockId>". Stable for the
// cell's lifetime, different for every cell, leaks no page or tab ID.
QString serviceDocId(const QString& ownerKey, const QString& blockId);
// The REPL fence of an assist request's provider ID: "biwa" -> "zinc-repl", "gambit" ->
// "zinc-repl-gambit", "<package>/<provider>" -> "zinc-repl:<package>/<provider>".
QString fenceOfProviderId(const QString& providerId);

// A "completions" or "hover" reply (the provider protocol's assist reply). Malformed content is
// kMalformedResult; `ok` with no payload fields is possible only with an error.
Result<ReplAssistReply, ExtensionError> parseServiceReply(const QByteArray& json);
// The numeric "id" of a frame that is a JSON object with one, whatever else is wrong with it.
std::optional<quint64> serviceFrameId(const QByteArray& json);
// The "op" of a frame, empty when it is not a JSON object with a string op.
QString serviceFrameOp(const QByteArray& json);
// True when `json` is not a JSON object at all (protocol violation, not a malformed reply).
bool isNotJsonObject(const QByteArray& json);

}  // namespace zinc::extensions
