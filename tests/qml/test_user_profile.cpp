#include <catch2/catch_test_macros.hpp>

#include <QBuffer>
#include <QColor>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <QSettings>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUrl>
#include <QVariantMap>

#include "ui/Clipboard.hpp"
#include "ui/DataStore.hpp"
#include "ui/UserProfile.hpp"
#include "ui/UserProfileGui.hpp"
#include "ui/qml_types.hpp"

namespace profile = zinc::ui::user_profile;

namespace {

QImage solidImage(int width, int height, const QColor& color) {
    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(color);
    return image;
}

QImage decodeDataUrl(const QString& dataUrl) {
    const auto comma = dataUrl.indexOf(QLatin1Char(','));
    if (comma < 0) return {};
    return QImage::fromData(QByteArray::fromBase64(dataUrl.mid(comma + 1).toLatin1()), "PNG");
}

// Restores the persisted local profile so tests don't leak into each other or the app.
auto preserveUserProfileSettings() {
    QSettings settings;
    const QStringList keys{QStringLiteral("user/profile_color"), QStringLiteral("user/avatar")};
    QVariantMap original;
    for (const auto& key : keys) original.insert(key, settings.value(key));
    for (const auto& key : keys) settings.remove(key);
    return qScopeGuard([keys, original] {
        QSettings restore;
        for (const auto& key : keys) {
            if (original.value(key).isValid()) restore.setValue(key, original.value(key));
            else restore.remove(key);
        }
    });
}

} // namespace

TEST_CASE("UserProfile: avatar is a square, circular PNG data URL", "[user-profile]") {
    const auto dataUrl = profile::avatar_data_url(solidImage(300, 120, Qt::red));
    REQUIRE(dataUrl.startsWith(QStringLiteral("data:image/png;base64,")));

    const auto decoded = decodeDataUrl(dataUrl);
    REQUIRE_FALSE(decoded.isNull());
    CHECK(decoded.width() == profile::kAvatarSize);
    CHECK(decoded.height() == profile::kAvatarSize);
    // Corners are transparent so the picture renders as a circle; the center is opaque.
    CHECK(qAlpha(decoded.pixel(0, 0)) == 0);
    CHECK(qAlpha(decoded.pixel(decoded.width() - 1, decoded.height() - 1)) == 0);
    const auto center = decoded.pixelColor(decoded.width() / 2, decoded.height() / 2);
    CHECK(center.alpha() == 255);
    CHECK(center.red() == 255);

    CHECK(profile::avatar_data_url(QImage()).isEmpty());
}

TEST_CASE("UserProfile: incoming avatars and colors are sanitized", "[user-profile]") {
    const auto valid = profile::avatar_data_url(solidImage(40, 40, Qt::blue));
    CHECK(profile::sanitized_avatar_data_url(valid) == valid);
    CHECK(profile::sanitized_avatar_data_url(QString()).isEmpty());
    CHECK(profile::sanitized_avatar_data_url(QStringLiteral("https://example.com/a.png")).isEmpty());
    CHECK(profile::sanitized_avatar_data_url(QStringLiteral("data:image/png;base64,notapng")).isEmpty());
    CHECK(profile::sanitized_avatar_data_url(
              QStringLiteral("data:image/png;base64,") + QString(profile::kMaxAvatarDataUrlLength, QLatin1Char('A')))
              .isEmpty());

    // Oversized images are rejected even when they decode.
    QImage huge = solidImage(1024, 1024, Qt::green);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    huge.save(&buffer, "PNG");
    CHECK(profile::sanitized_avatar_data_url(QStringLiteral("data:image/png;base64,")
                                             + QString::fromLatin1(bytes.toBase64())).isEmpty());

    CHECK(profile::sanitized_profile_color(QStringLiteral("#A1B2C3")) == QStringLiteral("#a1b2c3"));
    CHECK(profile::sanitized_profile_color(QStringLiteral(" #a1b2c3 ")) == QStringLiteral("#a1b2c3"));
    CHECK(profile::sanitized_profile_color(QStringLiteral("red")).isEmpty());
    CHECK(profile::sanitized_profile_color(QStringLiteral("#abc")).isEmpty());
    CHECK(profile::sanitized_profile_color(QStringLiteral("#a1b2c3; drop")).isEmpty());
}

TEST_CASE("UserProfile: avatar hash identifies the picture", "[user-profile]") {
    const auto red = profile::avatar_data_url(solidImage(40, 40, Qt::red));
    const auto blue = profile::avatar_data_url(solidImage(40, 40, Qt::blue));
    CHECK(profile::avatar_hash(QString()).isEmpty());
    CHECK(profile::avatar_hash(red).size() == 32);
    CHECK(profile::avatar_hash(red) == profile::avatar_hash(red));
    CHECK(profile::avatar_hash(red) != profile::avatar_hash(blue));
}

TEST_CASE("UserProfile: default colors come from the palette", "[user-profile]") {
    const auto palette = profile::color_palette();
    REQUIRE(palette.size() >= 8);
    for (const auto& color : palette) CHECK(profile::sanitized_profile_color(color) == color);

    for (int i = 0; i < 20; ++i) CHECK(palette.contains(profile::random_profile_color()));

    const auto seeded = profile::fallback_profile_color(QStringLiteral("contact-bob"));
    CHECK(palette.contains(seeded));
    CHECK(profile::fallback_profile_color(QStringLiteral("contact-bob")) == seeded);
}

TEST_CASE("DataStore: current user gets a persistent random color and an optional avatar",
          "[user-profile][datastore]") {
    const auto restore = preserveUserProfileSettings();
    zinc::ui::DataStore store;
    QSignalSpy changed(&store, &zinc::ui::DataStore::currentUserProfileChanged);

    const auto color = store.currentUserProfile().value(QStringLiteral("color")).toString();
    CHECK(profile::color_palette().contains(color));
    CHECK(store.currentUserProfile().value(QStringLiteral("color")).toString() == color);
    CHECK(QSettings().value(QStringLiteral("user/profile_color")).toString() == color);
    CHECK(store.currentUserProfile().value(QStringLiteral("avatar")).toString().isEmpty());

    REQUIRE_FALSE(store.setCurrentUserColor(QStringLiteral("not a color")));
    REQUIRE(store.setCurrentUserColor(QStringLiteral("#123ABC")));
    CHECK(store.currentUserProfile().value(QStringLiteral("color")).toString() == QStringLiteral("#123abc"));

    REQUIRE_FALSE(store.setCurrentUserAvatar(QStringLiteral("data:image/png;base64,bad")));
    const auto avatar = profile::avatar_data_url(solidImage(80, 80, Qt::yellow));
    REQUIRE(store.setCurrentUserAvatar(avatar));
    CHECK(store.currentUserProfile().value(QStringLiteral("avatar")).toString() == avatar);
    CHECK(store.currentUserProfile().value(QStringLiteral("avatarHash")).toString() == profile::avatar_hash(avatar));
    CHECK(changed.count() == 2);

    // Clearing with an empty string removes the picture and falls back to the color.
    REQUIRE(store.setCurrentUserAvatar(QString()));
    CHECK(store.currentUserProfile().value(QStringLiteral("avatar")).toString().isEmpty());
    CHECK(changed.count() == 3);
}

TEST_CASE("DataStore: shared user profiles are stored per contact", "[user-profile][datastore][share]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    QSignalSpy usersChanged(&store, &zinc::ui::DataStore::sharedUsersChanged);

    const auto contact = QStringLiteral("contact-bob");
    const auto fallback = store.sharedUserProfile(contact);
    CHECK(fallback.value(QStringLiteral("color")).toString() == profile::fallback_profile_color(contact));
    CHECK(fallback.value(QStringLiteral("avatar")).toString().isEmpty());

    const auto avatar = profile::avatar_data_url(solidImage(64, 64, Qt::cyan));
    store.applySharedUserProfile(contact, QVariantMap{{QStringLiteral("color"), QStringLiteral("#00AA55")},
                                                      {QStringLiteral("avatar"), avatar}});
    auto stored = store.sharedUserProfile(contact);
    CHECK(stored.value(QStringLiteral("color")).toString() == QStringLiteral("#00aa55"));
    CHECK(stored.value(QStringLiteral("avatar")).toString() == avatar);
    CHECK(usersChanged.count() == 1);

    // Re-applying the same profile is a no-op so repeated share payloads don't churn the UI.
    store.applySharedUserProfile(contact, QVariantMap{{QStringLiteral("color"), QStringLiteral("#00aa55")},
                                                      {QStringLiteral("avatar"), avatar}});
    CHECK(usersChanged.count() == 1);

    // Invalid fields from a peer are dropped rather than stored.
    store.applySharedUserProfile(contact, QVariantMap{{QStringLiteral("color"), QStringLiteral("javascript:")},
                                                      {QStringLiteral("avatar"), QStringLiteral("file:///etc/passwd")}});
    stored = store.sharedUserProfile(contact);
    CHECK(stored.value(QStringLiteral("color")).toString() == profile::fallback_profile_color(contact));
    CHECK(stored.value(QStringLiteral("avatar")).toString().isEmpty());

    // Hash-only updates keep the stored picture when it matches and clear it when the hash is empty.
    store.applySharedUserProfile(contact, QVariantMap{{QStringLiteral("avatar"), avatar}});
    const auto hashOnly = [&](const QString& hash) {
        store.applySharedUserProfile(contact, QVariantMap{{QStringLiteral("color"), QStringLiteral("#00aa55")},
                                                          {QStringLiteral("avatarHash"), hash}});
        return store.sharedUserProfile(contact).value(QStringLiteral("avatar")).toString();
    };
    usersChanged.clear();
    CHECK(hashOnly(profile::avatar_hash(avatar)) == avatar);
    CHECK(usersChanged.count() == 1); // color changed, picture kept
    CHECK(hashOnly(profile::avatar_hash(avatar)) == avatar);
    CHECK(usersChanged.count() == 1);
    // A hash we have no picture for keeps the last known picture until the full image arrives.
    CHECK(hashOnly(QStringLiteral("0123456789abcdef0123456789abcdef")) == avatar);
    CHECK(hashOnly(QString()).isEmpty());

    store.applySharedUserProfile(contact, QVariantMap{{QStringLiteral("avatar"), avatar}});
    store.removeSharedContact(contact);
    CHECK(store.sharedUserProfile(contact).value(QStringLiteral("avatar")).toString().isEmpty());
}

TEST_CASE("Clipboard: importing a profile picture produces a valid avatar", "[user-profile]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("portrait.jpg"));
    REQUIRE(solidImage(400, 600, Qt::magenta).save(path, "JPG"));

    zinc::ui::Clipboard clipboard;
    const auto dataUrl = clipboard.importAvatarImage(QUrl::fromLocalFile(path));
    CHECK(profile::sanitized_avatar_data_url(dataUrl) == dataUrl);
    CHECK(decodeDataUrl(dataUrl).width() == profile::kAvatarSize);
    CHECK(clipboard.importAvatarImage(QUrl::fromLocalFile(dir.filePath(QStringLiteral("missing.png")))).isEmpty());
}

TEST_CASE("QML: direct share payloads carry the sender profile", "[user-profile][share][direct-sync]") {
    const auto restore = preserveUserProfileSettings();
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        Item {
            id: hostRoot
            property string sentPayload: ""
            property alias sync: sync
            QtObject {
                id: fakeController
                signal peerDisconnected(string id)
                function isPeerConnected(id) { return false }
                function connectDirectSharePeer(id, host, port) {}
                function sendDirectSharePayload(id, channel, json) { hostRoot.sentPayload = json; return true }
            }
            ShareContactSync {
                id: sync
                syncController: fakeController
                contact: ({ contactId: "contact-bob", shareChannelId: "channel-1" })
            }
            function prepare(avatar) {
                DataStore.resetDatabase()
                DataStore.setCurrentUserColor("#3a8fd6")
                DataStore.setCurrentUserAvatar(avatar)
                const pageId = DataStore.createPage("Shared plan", "", "", 0, 0)
                DataStore.setPageShareAccess(pageId, "contact-bob", "view")
            }
            function receive(json) { sync.applyPayload(json) }
        }
    )", QUrl("qrc:/qt/qml/zinc/ShareProfileTest.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);

    const auto avatar = profile::avatar_data_url(solidImage(70, 70, Qt::darkGreen));
    REQUIRE(QMetaObject::invokeMethod(host.get(), "prepare", Q_ARG(QVariant, avatar)));
    REQUIRE(QMetaObject::invokeMethod(host->property("sync").value<QObject*>(), "sendPages"));
    const auto sent = QJsonDocument::fromJson(host->property("sentPayload").toString().toUtf8()).object();
    const auto sentProfile = sent.value(QStringLiteral("senderProfile")).toObject();
    CHECK(sentProfile.value(QStringLiteral("color")).toString() == QStringLiteral("#3a8fd6"));
    CHECK(sentProfile.value(QStringLiteral("avatar")).toString() == avatar);
    CHECK(sentProfile.value(QStringLiteral("avatarHash")).toString() == profile::avatar_hash(avatar));

    auto* sync = host->property("sync").value<QObject*>();
    const auto sendProfile = [&]() {
        REQUIRE(QMetaObject::invokeMethod(sync, "sendPages"));
        return QJsonDocument::fromJson(host->property("sentPayload").toString().toUtf8())
            .object().value(QStringLiteral("senderProfile")).toObject();
    };
    // Later payloads on the same connection carry only the hash.
    auto repeat = sendProfile();
    CHECK_FALSE(repeat.contains(QStringLiteral("avatar")));
    CHECK(repeat.value(QStringLiteral("avatarHash")).toString() == profile::avatar_hash(avatar));

    // A new picture is sent once.
    const auto newAvatar = profile::avatar_data_url(solidImage(70, 70, Qt::darkBlue));
    REQUIRE(store->setCurrentUserAvatar(newAvatar));
    CHECK(sendProfile().value(QStringLiteral("avatar")).toString() == newAvatar);
    CHECK_FALSE(sendProfile().contains(QStringLiteral("avatar")));

    // After a disconnect the peer may have missed it, so the next connection resends the picture.
    auto* controller = sync->property("syncController").value<QObject*>();
    REQUIRE(QMetaObject::invokeMethod(controller, "peerDisconnected", Q_ARG(QString, QStringLiteral("contact-bob"))));
    CHECK(sendProfile().value(QStringLiteral("avatar")).toString() == newAvatar);

    // The receiving side stores the profile under the contact that sent it.
    QJsonObject incoming = sent;
    incoming.insert(QStringLiteral("shareChannelId"), QStringLiteral("channel-1"));
    QJsonObject peerProfile{{QStringLiteral("color"), QStringLiteral("#c955b0")},
                            {QStringLiteral("avatar"), avatar}};
    incoming.insert(QStringLiteral("senderProfile"), peerProfile);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "receive", Q_ARG(QVariant, QString::fromUtf8(
        QJsonDocument(incoming).toJson(QJsonDocument::Compact)))));
    const auto stored = store->sharedUserProfile(QStringLiteral("contact-bob"));
    CHECK(stored.value(QStringLiteral("color")).toString() == QStringLiteral("#c955b0"));
    CHECK(stored.value(QStringLiteral("avatar")).toString() == avatar);
}

TEST_CASE("QML: page tree shows the shared user's avatar", "[user-profile][qml][pagetree][share]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 640; height: 480; visible: true
            function shareFrom(contactId, profile) {
                DataStore.resetDatabase()
                const pageId = DataStore.createPage("Bob's plan", "", "", 0, 0)
                DataStore.setPageShareAccess(pageId, "outgoing", "view")
                const pages = DataStore.getSharePagesForContact("outgoing")
                DataStore.deletePage(pageId)
                DataStore.applySharedUserProfile(contactId, profile)
                DataStore.applyIncomingSharedPages(contactId, pages)
                pageTree.loadPagesFromStorage()
            }
            function setProfile(contactId, profile) { DataStore.applySharedUserProfile(contactId, profile) }
            PageTree {
                id: pageTree
                anchors.fill: parent
                showNewPageButton: false
                showNewNotebookButton: false
                showSortButton: false
            }
        }
    )", QUrl("qrc:/qt/qml/zinc/PageTreeAvatarTest.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);

    const auto avatar = profile::avatar_data_url(solidImage(64, 64, Qt::darkRed));
    const QVariant colorOnly = QVariantMap{{QStringLiteral("color"), QStringLiteral("#2e9e8f")}};
    REQUIRE(QMetaObject::invokeMethod(host.get(), "shareFrom", Q_ARG(QVariant, QStringLiteral("contact-bob")),
                                      Q_ARG(QVariant, colorOnly)));
    QTest::qWait(50);

    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    // ListView delegates are visual children only, so walk childItems() rather than findChildren().
    const auto findAvatar = [&]() -> QQuickItem* {
        QList<QQuickItem*> pending{window->contentItem()};
        while (!pending.isEmpty()) {
            auto* item = pending.takeFirst();
            if (item->objectName().startsWith(QStringLiteral("pageTreeUserAvatar_")) && item->isVisible()) return item;
            pending.append(item->childItems());
        }
        return nullptr;
    };
    auto* badge = findAvatar();
    REQUIRE(badge);
    CHECK(badge->property("userColor").value<QColor>() == QColor(QStringLiteral("#2e9e8f")));
    CHECK(badge->property("avatar").toString().isEmpty());

    const QVariant withPicture = QVariantMap{{QStringLiteral("color"), QStringLiteral("#2e9e8f")},
                                             {QStringLiteral("avatar"), avatar}};
    REQUIRE(QMetaObject::invokeMethod(host.get(), "setProfile", Q_ARG(QVariant, QStringLiteral("contact-bob")),
                                      Q_ARG(QVariant, withPicture)));
    QTest::qWait(50);
    badge = findAvatar();
    REQUIRE(badge);
    CHECK(badge->property("avatar").toString() == avatar);
    CHECK(badge->property("hasPicture").toBool());
}

TEST_CASE("QML: user settings edits the profile picture and color", "[user-profile][qml][settings]") {
    const auto restore = preserveUserProfileSettings();
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 480; height: 800; visible: true
            UserSettingsPage { anchors.fill: parent }
        }
    )", QUrl("qrc:/qt/qml/zinc/UserSettingsProfileTest.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    auto* store = engine.singletonInstance<zinc::ui::DataStore*>("zinc", "DataStore");
    REQUIRE(store);
    QTest::qWait(30);

    const auto find = [&](const QString& name) -> QQuickItem* {
        QList<QQuickItem*> pending{window->contentItem()};
        while (!pending.isEmpty()) {
            auto* item = pending.takeFirst();
            if (item->objectName() == name) return item;
            pending.append(item->childItems());
        }
        return nullptr;
    };
    auto* preview = find(QStringLiteral("profileAvatarPreview"));
    auto* swatch = find(QStringLiteral("profileColorSwatch_2"));
    auto* removeButton = find(QStringLiteral("removeProfilePictureButton"));
    REQUIRE(preview);
    REQUIRE(swatch);
    REQUIRE(removeButton);
    CHECK_FALSE(removeButton->isEnabled());

    const auto swatchColor = profile::color_palette().at(2);
    REQUIRE(QMetaObject::invokeMethod(swatch, "clicked"));
    QTest::qWait(10);
    CHECK(store->currentUserProfile().value(QStringLiteral("color")).toString() == swatchColor);
    CHECK(preview->property("userColor").value<QColor>() == QColor(swatchColor));

    const auto avatar = profile::avatar_data_url(solidImage(64, 64, Qt::gray));
    REQUIRE(store->setCurrentUserAvatar(avatar));
    QTest::qWait(10);
    CHECK(preview->property("avatar").toString() == avatar);
    CHECK(removeButton->isEnabled());
    REQUIRE(QMetaObject::invokeMethod(removeButton, "clicked"));
    QTest::qWait(10);
    CHECK(store->currentUserProfile().value(QStringLiteral("avatar")).toString().isEmpty());
    CHECK_FALSE(removeButton->isEnabled());
}

TEST_CASE("QML: a shared page auto-merged from the peer is sent back to it", "[share][direct-sync][shared-merge]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        Item {
            id: hostRoot
            property int sendCount: 0
            property string lastSent: ""
            property string mirrorId: ""
            property var sync: sync
            QtObject {
                id: fakeController
                signal peerDisconnected(string id)
                function isPeerConnected(id) { return false }
                function connectDirectSharePeer(id, host, port) {}
                function sendDirectSharePayload(id, channel, json) {
                    hostRoot.sendCount++; hostRoot.lastSent = json; return true }
            }
            ShareContactSync {
                id: sync
                syncController: fakeController
                contact: ({ contactId: "contact-maya", shareChannelId: "channel-1" })
            }
            function doc(a, b) { return a + "\nline two\nline three\n" + b + "\n" }
            // This device is Sam: a mirror of Maya's page, edited here on one line while a newer
            // version of Maya's page with a different line edited arrives.
            function prepare() {
                DataStore.resetDatabase()
                const ownerId = DataStore.createPage("Weekend trip plan", "", "", 0, 0)
                DataStore.savePageContentMarkdown(ownerId, doc("one", "four"))
                DataStore.setPageShareAccess(ownerId, "contact-sam", "edit")
                const pages = DataStore.getSharePagesForContact("contact-sam")
                DataStore.deletePage(ownerId)
                DataStore.applyIncomingSharedPages("contact-maya", pages)
                for (const p of DataStore.getAllPages()) if (p.sourcePageId === ownerId) mirrorId = p.pageId
                DataStore.savePageContentMarkdown(mirrorId, doc("one", "four-Sam"))
                const mayaEdit = Object.assign({}, pages[0])
                mayaEdit.contentMarkdown = doc("one-Maya", "four")
                mayaEdit.updatedAt = new Date(Date.now() + 5000).toISOString()
                delete mayaEdit.contentPatch
                return JSON.stringify({ kind: "directSharePages", shareChannelId: "channel-1",
                                        sharedPages: [mayaEdit] })
            }
            function receive(json) { sendCount = 0; sync.applyPayload(json) }
            function mirrorText() { return DataStore.getPageContentMarkdown(mirrorId) }
        }
    )", QUrl("qrc:/qt/qml/zinc/ShareMergeBackTest.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);

    QVariant payload;
    REQUIRE(QMetaObject::invokeMethod(host.get(), "prepare", Q_RETURN_ARG(QVariant, payload)));
    // Let the sends triggered by the local setup go out, then watch only what the merge causes.
    QTest::qWait(500);
    REQUIRE(QMetaObject::invokeMethod(host.get(), "receive", Q_ARG(QVariant, payload)));

    QVariant text;
    REQUIRE(QMetaObject::invokeMethod(host.get(), "mirrorText", Q_RETURN_ARG(QVariant, text)));
    const QString merged = QStringLiteral("one-Maya\nline two\nline three\nfour-Sam\n");
    REQUIRE(text.toString() == merged); // merged here, no conflict

    // The merged page goes back to the peer once the incoming batch is applied.
    for (int waited = 0; waited < 2000 && host->property("sendCount").toInt() == 0; waited += 50)
        QTest::qWait(50);
    REQUIRE(host->property("sendCount").toInt() > 0);
    const auto sent = QJsonDocument::fromJson(
        host->property("lastSent").toString().toUtf8()).object();
    const auto pages = sent.value(QStringLiteral("sharedPages")).toArray();
    REQUIRE(pages.size() == 1);
    CHECK(pages.at(0).toObject().value(QStringLiteral("contentMarkdown")).toString() == merged);
}
