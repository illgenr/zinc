#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>

namespace {

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

} // namespace

TEST_CASE("QML: PageTree exposes share actions for pages and notebooks", "[qml][share][pagetree]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!qml.isEmpty());
    REQUIRE(qml.contains(QStringLiteral("signal sharePageRequested(string pageId, string title)")));
    REQUIRE(qml.contains(QStringLiteral("signal shareNotebookRequested(string notebookId, string title)")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"pageTreeSharePageMenuItem\"")));
    REQUIRE(qml.contains(QStringLiteral("text: \"Share Page\"")));
    REQUIRE(qml.contains(QStringLiteral("root.sharePageRequested(pageContextMenu.targetPageId")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"pageTreeShareNotebookMenuItem\"")));
    REQUIRE(qml.contains(QStringLiteral("text: \"Share Notebook\"")));
    REQUIRE(qml.contains(QStringLiteral("root.shareNotebookRequested(pageContextMenu.targetNotebookId")));
}

TEST_CASE("QML: Main routes page tree and editor share actions", "[qml][share][main]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!qml.isEmpty());
    REQUIRE(qml.contains(QStringLiteral("function openShareDialog(kind, targetId, title)")));
    REQUIRE(qml.contains(QStringLiteral("id: shareTargetDialog")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.getSharedUsers()")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.saveSharedContact(contactId, userName, deviceName,")));
    REQUIRE(qml.contains(QStringLiteral("onSharePageRequested: function(pageId, title)")));
    REQUIRE(qml.contains(QStringLiteral("onShareNotebookRequested: function(notebookId, title)")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"desktopEditorSharePageMenuItem\"")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"mobileEditorSharePageMenuItem\"")));
    REQUIRE(qml.contains(QStringLiteral("text: \"Share Page\"")));
}

TEST_CASE("QML: PairingDialog emits share-paired users", "[qml][share][pairing]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/PairingDialog.qml"));
    REQUIRE(!qml.isEmpty());
    REQUIRE(qml.contains(QStringLiteral("signal shareUserPaired(string contactId, string userName, string deviceName,")));
    REQUIRE(qml.contains(QStringLiteral("property bool sharePairingRequested: false")));
    REQUIRE(qml.contains(QStringLiteral("property bool peerSharePairingRequested: false")));
    REQUIRE(qml.contains(QStringLiteral("property string peerUserName: \"\"")));
    REQUIRE(qml.contains(QStringLiteral("userName: DataStore.currentUserName()")));
    REQUIRE(qml.contains(QStringLiteral("sharePairingRequested: sharePairingRequested")));
    REQUIRE(qml.contains(QStringLiteral("root.shareUserPaired(peerDeviceId, userName, deviceName,")));
    REQUIRE(qml.contains(QStringLiteral("directSharePairing: sharePairingRequested")));
}

TEST_CASE("QML: shared view-only pages disable editor focus and selection", "[qml][share][readonly]") {
    const auto markdownEditor = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/MarkdownEditor.qml"));
    const auto blockEditor = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/BlockEditor.qml"));
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));

    REQUIRE(markdownEditor.contains(QStringLiteral("property bool readOnly: false")));
    REQUIRE(markdownEditor.contains(QStringLiteral("readOnly: root.readOnly")));
    REQUIRE(markdownEditor.contains(QStringLiteral("activeFocusOnPress: !root.readOnly")));
    REQUIRE(blockEditor.contains(QStringLiteral("property bool readOnly: false")));
    REQUIRE(blockEditor.contains(QStringLiteral("enabled: !root.readOnly")));
    REQUIRE(main.contains(QStringLiteral("isReadOnly: !!page.isReadOnly")));
}

TEST_CASE("QML: direct share sync is contact-scoped", "[qml][share][direct-sync]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/sync/ShareContactSync.qml"));
    REQUIRE(!qml.isEmpty());
    REQUIRE(qml.contains(QStringLiteral("property string channelId")));
    REQUIRE(qml.contains(QStringLiteral("configureDirectShare(channelId")));
    REQUIRE(qml.contains(QStringLiteral("kind: \"directSharePages\"")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.getSharePagesForContact(contactId)")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.applyIncomingSharedPages(contactId")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.freezeIncomingSharedPages(contactId")));
}
