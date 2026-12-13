#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QTest>
#include <QUrl>
#include <QVariant>

#include <memory>

#include "ui/qml_types.hpp"

TEST_CASE("QML: Pair to Share sends a share request to a typed address", "[qml][share][pairing]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            id: host
            width: 800
            height: 700
            visible: true
            property alias dialog: dialog
            property alias fake: fake
            property string previousUserName: ""
            QtObject {
                id: fake
                property var discoveredPeers: []
                property int requests: 0
                property string lastHost: ""
                property int lastPort: 0
                property string lastUser: ""
                signal directShareResponseReceived(string deviceId, string deviceName, string userName,
                                                   bool accepted, bool blocked, string reason,
                                                   string shareChannelId, string host, int port)
                signal error(string message)
                function requestDirectShare(id, host, port, user) { return "channel-discovered" }
                function requestDirectShareByHost(h, p, user) {
                    requests++; lastHost = h; lastPort = p; lastUser = user; return "channel-address"
                }
            }
            SharedUserPairingDialog {
                id: dialog
                parent: Overlay.overlay
                syncController: fake
                property string paired: ""
                onUserPaired: function(contactId) { paired = contactId }
            }
            function prepare() {
                previousUserName = DataStore.currentUserName()
                DataStore.resetDatabase()
                DataStore.setCurrentUserName("Desk User")
            }
            function restore() { DataStore.setCurrentUserName(previousUserName) }
            function contact(contactId) {
                for (const user of DataStore.getSharedUsers()) if (user.contactId === contactId) return user
                return ({})
            }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SharedUserPairingDialogHost.qml")));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    REQUIRE(QMetaObject::invokeMethod(root.get(), "prepare"));
    auto* dialog = root->property("dialog").value<QObject*>();
    auto* fake = root->property("fake").value<QObject*>();
    REQUIRE(dialog);
    REQUIRE(fake);
    QMetaObject::invokeMethod(dialog, "open");
    REQUIRE(QTest::qWaitFor([&] { return dialog->property("opened").toBool(); }));

    auto* hostField = dialog->findChild<QObject*>(QStringLiteral("sharedUserAddressHostField"));
    auto* portField = dialog->findChild<QObject*>(QStringLiteral("sharedUserAddressPortField"));
    auto* pairButton = dialog->findChild<QObject*>(QStringLiteral("sharedUserAddressPairButton"));
    REQUIRE(hostField);
    REQUIRE(portField);
    REQUIRE(pairButton);

    // No address, no request.
    CHECK_FALSE(pairButton->property("enabled").toBool());

    // A bad port is reported and nothing is sent.
    hostField->setProperty("text", QStringLiteral("  server.tail1.ts.net "));
    portField->setProperty("text", QStringLiteral("80ab"));
    REQUIRE(pairButton->property("enabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(pairButton, "clicked"));
    CHECK(fake->property("requests").toInt() == 0);
    CHECK(dialog->property("statusMessage").toString() == QStringLiteral("Invalid port"));

    // A good address sends one request with the user's name and waits for the answer.
    portField->setProperty("text", QStringLiteral("47999"));
    REQUIRE(QMetaObject::invokeMethod(pairButton, "clicked"));
    CHECK(fake->property("requests").toInt() == 1);
    CHECK(fake->property("lastHost").toString() == QStringLiteral("server.tail1.ts.net"));
    CHECK(fake->property("lastPort").toInt() == 47999);
    CHECK(fake->property("lastUser").toString() == QStringLiteral("Desk User"));
    CHECK(dialog->property("pendingChannelId").toString() == QStringLiteral("channel-address"));
    CHECK_FALSE(pairButton->property("enabled").toBool()); // one request at a time

    const auto respond = [&](const QString& deviceId, bool accepted, const QString& channel) {
        REQUIRE(QMetaObject::invokeMethod(fake, "directShareResponseReceived",
            Q_ARG(QString, deviceId), Q_ARG(QString, QStringLiteral("server")),
            Q_ARG(QString, QStringLiteral("Team Server")), Q_ARG(bool, accepted), Q_ARG(bool, false),
            Q_ARG(QString, QString()), Q_ARG(QString, channel),
            Q_ARG(QString, QStringLiteral("100.64.0.5")), Q_ARG(int, 47888)));
    };
    const auto contact = [&](const QString& id) {
        QVariant out;
        REQUIRE(QMetaObject::invokeMethod(root.get(), "contact", Q_RETURN_ARG(QVariant, out), Q_ARG(QVariant, id)));
        return out.toMap();
    };

    // A response on another channel is not this request's answer.
    respond(QStringLiteral("dev-other"), true, QStringLiteral("channel-other"));
    CHECK(contact(QStringLiteral("dev-other")).isEmpty());
    CHECK(dialog->property("paired").toString().isEmpty());

    // The answer names the device; the contact keeps the typed address, not the reply's IP.
    respond(QStringLiteral("dev-server"), true, QStringLiteral("channel-address"));
    const auto saved = contact(QStringLiteral("dev-server"));
    CHECK(saved.value(QStringLiteral("displayName")).toString() == QStringLiteral("Team Server"));
    CHECK(saved.value(QStringLiteral("shareChannelId")).toString() == QStringLiteral("channel-address"));
    CHECK(saved.value(QStringLiteral("host")).toString() == QStringLiteral("server.tail1.ts.net"));
    CHECK(saved.value(QStringLiteral("port")).toInt() == 47999);
    CHECK(dialog->property("paired").toString() == QStringLiteral("dev-server"));
    CHECK(dialog->property("pendingChannelId").toString().isEmpty());
    CHECK(dialog->property("statusMessage").toString() == QStringLiteral("Share contact added"));

    // A refusal clears the request so the user can try again.
    REQUIRE(QMetaObject::invokeMethod(pairButton, "clicked"));
    respond(QStringLiteral("dev-server"), false, QStringLiteral("channel-address"));
    CHECK(dialog->property("pendingChannelId").toString().isEmpty());
    CHECK(dialog->property("statusMessage").toString() == QStringLiteral("The request was not accepted"));
    CHECK(pairButton->property("enabled").toBool());

    QMetaObject::invokeMethod(dialog, "close");
    REQUIRE(QMetaObject::invokeMethod(root.get(), "restore"));
}
