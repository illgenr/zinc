#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>
#include <memory>

namespace {

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    lines.reserve(errors.size());
    for (const auto& error : errors) {
        lines.append(error.toString());
    }
    return lines.join('\n');
}

std::unique_ptr<QObject> createLogicHost(QQmlEngine& engine, const QByteArray& body) {
    QQmlComponent component(&engine);
    component.setData(
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/sync/PairingLogic.js\" as Pairing\n"
        "QtObject {\n" + body + "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PairingLogicHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    auto root = std::unique_ptr<QObject>(component.create());
    REQUIRE(root);
    return root;
}

} // namespace

TEST_CASE("QML: PairingLogic shows IPv4-mapped hosts as plain IPv4", "[qml][sync][pairing]") {
    QQmlEngine engine;
    auto root = createLogicHost(engine,
        "  property string mapped: Pairing.displayHost(\"::ffff:192.168.1.9\")\n"
        "  property string plain: Pairing.displayHost(\"192.168.1.9\")\n"
        "  property string v6: Pairing.displayHost(\"fe80::1\")\n"
        "  property string missing: Pairing.displayHost(undefined)\n"
        "  property string endpoint: Pairing.endpointText(\"::ffff:10.0.0.2\", 47888)\n"
        "  property string noPort: Pairing.endpointText(\"10.0.0.2\", 0)\n");

    REQUIRE(root->property("mapped").toString() == QStringLiteral("192.168.1.9"));
    REQUIRE(root->property("plain").toString() == QStringLiteral("192.168.1.9"));
    REQUIRE(root->property("v6").toString() == QStringLiteral("fe80::1"));
    REQUIRE(root->property("missing").toString().isEmpty());
    REQUIRE(root->property("endpoint").toString() == QStringLiteral("10.0.0.2:47888"));
    REQUIRE(root->property("noPort").toString().isEmpty());
}

TEST_CASE("QML: PairingLogic ignores sync errors about other devices", "[qml][sync][pairing]") {
    QQmlEngine engine;
    auto root = createLogicHost(engine,
        "  property var probe: ({ host: \"192.168.1.9\", port: 47888 })\n"
        "  property bool other: Pairing.errorConcernsProbe(\"Connection refused (192.168.1.13:47888)\", probe)\n"
        "  property bool noise: Pairing.errorConcernsProbe(\"Failed to connect to :0\", probe)\n"
        "  property bool same: Pairing.errorConcernsProbe(\"The remote host closed the connection (192.168.1.9:47888)\", probe)\n"
        "  property bool mapped: Pairing.errorConcernsProbe(\"Connection timed out (::ffff:192.168.1.9:47888)\", probe)\n"
        "  property bool sameTo: Pairing.errorConcernsProbe(\"Failed to connect to 192.168.1.9:47888\", probe)\n"
        "  property bool general: Pairing.errorConcernsProbe(\"Pairing failed: peer not connected\", probe)\n"
        "  property bool none: Pairing.errorConcernsProbe(\"Connection refused (192.168.1.9:47888)\", null)\n");

    REQUIRE_FALSE(root->property("other").toBool());
    REQUIRE_FALSE(root->property("noise").toBool());
    REQUIRE(root->property("same").toBool());
    REQUIRE(root->property("mapped").toBool());
    REQUIRE(root->property("sameTo").toBool());
    REQUIRE(root->property("general").toBool());
    REQUIRE_FALSE(root->property("none").toBool());
}

TEST_CASE("QML: PairingLogic waits longer for a person to accept a pairing", "[qml][sync][pairing]") {
    QQmlEngine engine;
    auto root = createLogicHost(engine,
        "  property int pair: Pairing.probeTimeoutMs(\"pair\")\n"
        "  property int connect: Pairing.probeTimeoutMs(\"connect\")\n");

    REQUIRE(root->property("connect").toInt() == 8000);
    REQUIRE(root->property("pair").toInt() >= 60000);
}

TEST_CASE("QML: PairingLogic finds a discovered device's user name", "[qml][sync][pairing]") {
    QQmlEngine engine;
    auto root = createLogicHost(engine,
        "  property var peers: [{ deviceId: \"a\", userName: \"\" }, { deviceId: \"b\", userName: \" Raleigh \" }]\n"
        "  property string found: Pairing.discoveredUserName(peers, \"b\")\n"
        "  property string blank: Pairing.discoveredUserName(peers, \"a\")\n"
        "  property string missing: Pairing.discoveredUserName(peers, \"c\")\n"
        "  property string noList: Pairing.discoveredUserName(null, \"b\")\n");

    REQUIRE(root->property("found").toString() == QStringLiteral("Raleigh"));
    REQUIRE(root->property("blank").toString().isEmpty());
    REQUIRE(root->property("missing").toString().isEmpty());
    REQUIRE(root->property("noList").toString().isEmpty());
}

TEST_CASE("QML: PairingLogic parses an optional sync port", "[qml][sync][pairing]") {
    QQmlEngine engine;
    auto root = createLogicHost(engine,
        "  property int empty: Pairing.parsePort(\"  \")\n"
        "  property int given: Pairing.parsePort(\" 50000 \")\n"
        "  property int zero: Pairing.parsePort(\"0\")\n"
        "  property int tooLarge: Pairing.parsePort(\"65536\")\n"
        "  property int text: Pairing.parsePort(\"12ab\")\n"
        "  property int defaultPort: Pairing.defaultSyncPort\n");

    REQUIRE(root->property("defaultPort").toInt() == 47888);
    REQUIRE(root->property("empty").toInt() == 47888);
    REQUIRE(root->property("given").toInt() == 50000);
    REQUIRE(root->property("zero").toInt() == -1);
    REQUIRE(root->property("tooLarge").toInt() == -1);
    REQUIRE(root->property("text").toInt() == -1);
}

TEST_CASE("QML: PairingLogic labels and resolves a pairing started by network address", "[qml][sync][pairing]") {
    QQmlEngine engine;
    auto root = createLogicHost(engine,
        "  property var byHost: ({ deviceId: \"\", deviceName: \"\", host: \"laptop.tail1.ts.net\", port: 47888, byHost: true })\n"
        "  property string hostLabel: Pairing.probeLabel(byHost)\n"
        "  property string nameLabel: Pairing.probeLabel({ deviceId: \"id-1\", deviceName: \"Laptop\", host: \"h\" })\n"
        "  property string idLabel: Pairing.probeLabel({ deviceId: \"id-1\", deviceName: \"\", host: \"h\" })\n"
        "  property bool matches: Pairing.probeAwaitsHost(byHost, \"laptop.tail1.ts.net\", 47888)\n"
        "  property bool otherHost: Pairing.probeAwaitsHost(byHost, \"phone.tail1.ts.net\", 47888)\n"
        "  property bool otherPort: Pairing.probeAwaitsHost(byHost, \"laptop.tail1.ts.net\", 1)\n"
        "  property bool resolved: Pairing.probeAwaitsHost({ deviceId: \"id-1\", host: \"h\", port: 1, byHost: true }, \"h\", 1)\n"
        "  property bool discovered: Pairing.probeAwaitsHost({ deviceId: \"\", host: \"h\", port: 1 }, \"h\", 1)\n"
        "  property bool none: Pairing.probeAwaitsHost(null, \"h\", 1)\n");

    REQUIRE(root->property("hostLabel").toString() == QStringLiteral("laptop.tail1.ts.net"));
    REQUIRE(root->property("nameLabel").toString() == QStringLiteral("Laptop"));
    REQUIRE(root->property("idLabel").toString() == QStringLiteral("id-1"));
    REQUIRE(root->property("matches").toBool());
    REQUIRE_FALSE(root->property("otherHost").toBool());
    REQUIRE_FALSE(root->property("otherPort").toBool());
    REQUIRE_FALSE(root->property("resolved").toBool());
    REQUIRE_FALSE(root->property("discovered").toBool());
    REQUIRE_FALSE(root->property("none").toBool());
}

TEST_CASE("QML: PairingLogic matches share responses and keeps a typed share address", "[qml][share][pairing]") {
    QQmlEngine engine;
    auto root = createLogicHost(engine,
        "  property var byDevice: ({ deviceId: \"dev-1\", channelId: \"ch-1\", host: \"\", port: 0 })\n"
        "  property var byHost: ({ deviceId: \"\", channelId: \"ch-2\", host: \"server.tail1.ts.net\", port: 47999 })\n"
        "  property bool deviceMatch: Pairing.shareResponseMatches(byDevice, \"dev-1\", \"ch-1\")\n"
        "  property bool otherDevice: Pairing.shareResponseMatches(byDevice, \"dev-2\", \"ch-1\")\n"
        "  property bool otherChannel: Pairing.shareResponseMatches(byDevice, \"dev-1\", \"ch-9\")\n"
        "  property bool hostAnyDevice: Pairing.shareResponseMatches(byHost, \"dev-7\", \"ch-2\")\n"
        "  property bool hostOtherChannel: Pairing.shareResponseMatches(byHost, \"dev-7\", \"ch-1\")\n"
        "  property bool nothingPending: Pairing.shareResponseMatches(null, \"dev-1\", \"ch-1\")\n"
        "  property bool emptyChannel: Pairing.shareResponseMatches({ deviceId: \"\", channelId: \"\" }, \"dev-1\", \"\")\n"
        "  property var typed: Pairing.sharedContactEndpoint(byHost, \"100.64.0.5\", 47888)\n"
        "  property var replied: Pairing.sharedContactEndpoint(byDevice, \"192.168.1.9\", 47888)\n");

    REQUIRE(root->property("deviceMatch").toBool());
    REQUIRE_FALSE(root->property("otherDevice").toBool());
    REQUIRE_FALSE(root->property("otherChannel").toBool());
    REQUIRE(root->property("hostAnyDevice").toBool());
    REQUIRE_FALSE(root->property("hostOtherChannel").toBool());
    REQUIRE_FALSE(root->property("nothingPending").toBool());
    REQUIRE_FALSE(root->property("emptyChannel").toBool());

    const auto typed = root->property("typed").toMap();
    REQUIRE(typed.value(QStringLiteral("host")).toString() == QStringLiteral("server.tail1.ts.net"));
    REQUIRE(typed.value(QStringLiteral("port")).toInt() == 47999);
    const auto replied = root->property("replied").toMap();
    REQUIRE(replied.value(QStringLiteral("host")).toString() == QStringLiteral("192.168.1.9"));
    REQUIRE(replied.value(QStringLiteral("port")).toInt() == 47888);
}
