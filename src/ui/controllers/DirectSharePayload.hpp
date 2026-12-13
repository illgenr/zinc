#pragma once

#include <QList>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <optional>

namespace zinc::ui::direct_share {

// Pure helpers for the page payloads exchanged with a shared contact over a direct-share channel.
// The wire format is what the desktop sent before this moved to C++:
//   { kind: "directSharePages", shareChannelId, sharedPages, revokedSourcePageIds, senderProfile }
// SyncManager stamps kind and shareChannelId on the way out.

inline constexpr auto kPagesPayloadKind = "directSharePages";

struct ShareContact {
    QString contactId;
    QString displayName;
    QString deviceName;
    QString channelId;
    QString host;
    int port = 0;

    [[nodiscard]] bool hasEndpoint() const { return !host.trimmed().isEmpty() && port > 0 && port <= 65535; }
    // Fields that decide where and over which channel pages go; a change resets per-contact state.
    [[nodiscard]] bool sameRoute(const ShareContact& other) const {
        return channelId == other.channelId && host == other.host && port == other.port;
    }
};

// Contacts from DataStore::getSharedUsers() that can carry a share: both an id and a channel.
[[nodiscard]] QList<ShareContact> shareContactsFrom(const QVariantList& sharedUsers);

// The sender profile to attach. The avatar picture is included only when it differs from the
// one already sent on this connection (nullopt: nothing sent yet).
[[nodiscard]] QVariantMap senderProfileFor(const QVariantMap& currentProfile,
                                           const std::optional<QString>& sentAvatarHash);

// The JSON to send, or nullopt when there are no pages and no revocations to send.
[[nodiscard]] std::optional<QString> buildPagesPayload(const QVariantList& sharedPages,
                                                       const QVariantList& revokedSourcePageIds,
                                                       const QVariantMap& senderProfile);

struct IncomingPages {
    QVariantList sharedPages;
    QVariantList revokedSourcePageIds;
    std::optional<QVariantMap> senderProfile;
};

// Parses a received payload; nullopt for malformed JSON, another kind, or another channel.
[[nodiscard]] std::optional<IncomingPages> parsePagesPayload(const QString& json,
                                                             const QString& expectedChannelId);

} // namespace zinc::ui::direct_share
