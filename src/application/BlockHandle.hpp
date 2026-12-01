#pragma once

// Block handles (docs/application-api-ownership.md section 5.2). Ephemeral and opaque to callers:
//   block editor    bh1.<registration>.<epoch>.<blockId>
//   Markdown editor bh1.<registration>.<epoch>.t<textSeq>.<ordinal>
//   closed page     bh1.h.<revision>.<ordinal>
// Pure encode/decode and the resolution order of a handle against a live registration.

#include <QString>

#include <functional>
#include <optional>

#include "application/Authority.hpp"

namespace zinc::application {

struct BlockHandle {
    enum class Kind { Block, Text, Headless };
    Kind kind = Kind::Block;
    QString registrationId;  // Block, Text
    quint64 epoch = 0;       // Block, Text
    QString blockId;         // Block
    quint64 textSeq = 0;     // Text: the exact text state the ordinal refers to
    int ordinal = 0;         // Text, Headless: index of the block in the page's parse
    QString revision;        // Headless: revision token of the exact saved text
};

[[nodiscard]] QString encodeBlockHandle(const BlockHandle& handle);
// nullopt for anything that is not a well-formed handle (wrong prefix, missing parts, non-numeric epoch).
[[nodiscard]] std::optional<BlockHandle> decodeBlockHandle(const QString& text);

// What a handle is resolved against: the live registration it must belong to.
struct HandleTarget {
    QString registrationId;
    EndpointKind kind = EndpointKind::Block;
    quint64 epoch = 0;
    quint64 textSeq = 0;
    std::function<bool(const QString& blockId)> hasBlock;  // block mode
};

// Resolution order, first failure wins; returns the stale-target `details.reason` or nullopt when the
// handle is valid: "page-closed" (registration unknown or ended), "handle-expired" (epoch or editor
// kind differs), "block-deleted" (block ID gone), "revision-changed" (Markdown text state differs).
[[nodiscard]] std::optional<QString> staleReason(const BlockHandle& handle, const HandleTarget& target);

} // namespace zinc::application
