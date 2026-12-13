#include "ui/controllers/DirectSharePayload.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace zinc::ui::direct_share {

QList<ShareContact> shareContactsFrom(const QVariantList& sharedUsers) {
    QList<ShareContact> contacts;
    for (const auto& entry : sharedUsers) {
        const auto map = entry.toMap();
        ShareContact contact{
            map.value(QStringLiteral("contactId")).toString().trimmed(),
            map.value(QStringLiteral("displayName")).toString(),
            map.value(QStringLiteral("deviceName")).toString(),
            map.value(QStringLiteral("shareChannelId")).toString().trimmed(),
            map.value(QStringLiteral("host")).toString().trimmed(),
            map.value(QStringLiteral("port")).toInt(),
        };
        if (!contact.contactId.isEmpty() && !contact.channelId.isEmpty()) {
            contacts.append(std::move(contact));
        }
    }
    return contacts;
}

QVariantMap senderProfileFor(const QVariantMap& currentProfile,
                             const std::optional<QString>& sentAvatarHash) {
    const auto avatarHash = currentProfile.value(QStringLiteral("avatarHash")).toString();
    QVariantMap result{
        {QStringLiteral("color"), currentProfile.value(QStringLiteral("color"))},
        {QStringLiteral("avatarHash"), avatarHash},
    };
    if (!sentAvatarHash || *sentAvatarHash != avatarHash) {
        result.insert(QStringLiteral("avatar"), currentProfile.value(QStringLiteral("avatar")));
    }
    return result;
}

std::optional<QString> buildPagesPayload(const QVariantList& sharedPages,
                                         const QVariantList& revokedSourcePageIds,
                                         const QVariantMap& senderProfile) {
    if (sharedPages.isEmpty() && revokedSourcePageIds.isEmpty()) {
        return std::nullopt;
    }
    const QJsonObject obj{
        {QStringLiteral("kind"), QString::fromLatin1(kPagesPayloadKind)},
        {QStringLiteral("sharedPages"), QJsonArray::fromVariantList(sharedPages)},
        {QStringLiteral("revokedSourcePageIds"), QJsonArray::fromVariantList(revokedSourcePageIds)},
        {QStringLiteral("senderProfile"), QJsonObject::fromVariantMap(senderProfile)},
    };
    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

std::optional<IncomingPages> parsePagesPayload(const QString& json, const QString& expectedChannelId) {
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(json.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::nullopt;
    }
    const auto obj = doc.object();
    if (obj.value(QStringLiteral("kind")).toString() != QLatin1String(kPagesPayloadKind)
        || expectedChannelId.trimmed().isEmpty()
        || obj.value(QStringLiteral("shareChannelId")).toString() != expectedChannelId.trimmed()) {
        return std::nullopt;
    }
    IncomingPages incoming;
    incoming.sharedPages = obj.value(QStringLiteral("sharedPages")).toArray().toVariantList();
    incoming.revokedSourcePageIds = obj.value(QStringLiteral("revokedSourcePageIds")).toArray().toVariantList();
    const auto profile = obj.value(QStringLiteral("senderProfile"));
    if (profile.isObject()) {
        incoming.senderProfile = profile.toObject().toVariantMap();
    }
    return incoming;
}

} // namespace zinc::ui::direct_share
