#include <catch2/catch_test_macros.hpp>

#include <QJsonDocument>
#include <QJsonObject>

#include "ui/controllers/DirectSharePayload.hpp"

namespace ds = zinc::ui::direct_share;

TEST_CASE("Direct share payload helpers", "[daemon][share]") {
    SECTION("only contacts with an id and a channel can carry a share") {
        const auto contacts = ds::shareContactsFrom({
            QVariantMap{{QStringLiteral("contactId"), QStringLiteral("a")},
                        {QStringLiteral("shareChannelId"), QStringLiteral("ch-a")},
                        {QStringLiteral("host"), QStringLiteral("10.0.0.2")},
                        {QStringLiteral("port"), 47888}},
            QVariantMap{{QStringLiteral("contactId"), QStringLiteral("b")}},
            QVariantMap{{QStringLiteral("shareChannelId"), QStringLiteral("ch-c")}},
        });
        REQUIRE(contacts.size() == 1);
        CHECK(contacts.first().contactId == QStringLiteral("a"));
        CHECK(contacts.first().hasEndpoint());
        CHECK_FALSE(ds::ShareContact{QStringLiteral("x"), {}, {}, QStringLiteral("c"), {}, 0}.hasEndpoint());
    }

    SECTION("the avatar picture is sent once per connection") {
        const QVariantMap profile{{QStringLiteral("color"), QStringLiteral("#3a8fd6")},
                                  {QStringLiteral("avatar"), QStringLiteral("data:image/png;base64,AAAA")},
                                  {QStringLiteral("avatarHash"), QStringLiteral("h1")}};
        CHECK(ds::senderProfileFor(profile, std::nullopt).contains(QStringLiteral("avatar")));
        CHECK_FALSE(ds::senderProfileFor(profile, QStringLiteral("h1")).contains(QStringLiteral("avatar")));
        CHECK(ds::senderProfileFor(profile, QStringLiteral("h0")).contains(QStringLiteral("avatar")));
        CHECK(ds::senderProfileFor(profile, QStringLiteral("h1")).value(QStringLiteral("avatarHash"))
              == QStringLiteral("h1"));
    }

    SECTION("nothing to send builds no payload; a payload round-trips on its own channel only") {
        CHECK_FALSE(ds::buildPagesPayload({}, {}, {}).has_value());

        const QVariantList pages{QVariantMap{{QStringLiteral("pageId"), QStringLiteral("p1")}}};
        const auto json = ds::buildPagesPayload(pages, {QStringLiteral("gone")},
                                                {{QStringLiteral("color"), QStringLiteral("#fff")}});
        REQUIRE(json.has_value());
        // SyncManager stamps the channel id on the way out.
        auto obj = QJsonDocument::fromJson(json->toUtf8()).object();
        CHECK(obj.value(QStringLiteral("kind")).toString() == QLatin1String(ds::kPagesPayloadKind));
        obj.insert(QStringLiteral("shareChannelId"), QStringLiteral("ch-1"));
        const auto wire = QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));

        const auto parsed = ds::parsePagesPayload(wire, QStringLiteral("ch-1"));
        REQUIRE(parsed.has_value());
        CHECK(parsed->sharedPages.size() == 1);
        CHECK(parsed->revokedSourcePageIds == QVariantList{QStringLiteral("gone")});
        REQUIRE(parsed->senderProfile.has_value());
        CHECK(parsed->senderProfile->value(QStringLiteral("color")) == QStringLiteral("#fff"));

        CHECK_FALSE(ds::parsePagesPayload(wire, QStringLiteral("ch-2")).has_value());
        CHECK_FALSE(ds::parsePagesPayload(wire, QString()).has_value());
        CHECK_FALSE(ds::parsePagesPayload(QStringLiteral("{not json"), QStringLiteral("ch-1")).has_value());
        obj.insert(QStringLiteral("kind"), QStringLiteral("somethingElse"));
        CHECK_FALSE(ds::parsePagesPayload(
            QString::fromUtf8(QJsonDocument(obj).toJson()), QStringLiteral("ch-1")).has_value());
    }
}
