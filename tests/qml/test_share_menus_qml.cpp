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
    REQUIRE(qml.contains(QStringLiteral("signal sharedWithPageRequested(string pageId, string title)")));
    REQUIRE(qml.contains(QStringLiteral("signal sharedWithNotebookRequested(string notebookId, string title)")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"pageTreeSharePageMenuItem\"")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Share Page\")")));
    REQUIRE(qml.contains(QStringLiteral("root.sharePageRequested(pageContextMenu.targetPageId")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"pageTreeShareNotebookMenuItem\"")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Share Notebook\")")));
    REQUIRE(qml.contains(QStringLiteral("root.shareNotebookRequested(pageContextMenu.targetNotebookId")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"pageTreeSharedWithPageMenuItem\"")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"pageTreeSharedWithNotebookMenuItem\"")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Shared With…\")")));
}

TEST_CASE("QML: Main routes page tree and editor share actions", "[qml][share][main]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    const auto pairing = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/SharedUserPairingDialog.qml"));
    REQUIRE(!qml.isEmpty());
    REQUIRE(!pairing.isEmpty());
    REQUIRE(qml.contains(QStringLiteral("function openShareDialog(kind, targetId, title)")));
    REQUIRE(qml.contains(QStringLiteral("id: shareTargetDialog")));
    REQUIRE(qml.contains(QStringLiteral("id: sharedWithDialog")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.getSharedUsers()")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.getPageShareGrants(")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.getNotebookShareGrants(")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.revokePageShareAccess(")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.revokeNotebookShareAccess(")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.saveSharedContact(")));
    REQUIRE(qml.contains(QStringLiteral("onSharePageRequested: function(pageId, title)")));
    REQUIRE(qml.contains(QStringLiteral("onShareNotebookRequested: function(notebookId, title)")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"desktopEditorSharePageMenuItem\"")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"mobileEditorSharePageMenuItem\"")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"desktopEditorSharedWithMenuItem\"")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"mobileEditorSharedWithMenuItem\"")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"poppedEditorSharedWithMenuItem\"")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Share Page\")")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Shared With…\")")));
    REQUIRE(qml.contains(QStringLiteral("sharedUserPairingDialog.open()")));
    REQUIRE(qml.contains(QStringLiteral("onPairUserRequested:")));
    REQUIRE(pairing.contains(QStringLiteral("syncController.discoveredPeers")));
    REQUIRE(pairing.contains(QStringLiteral("requestDirectShare(")));
    REQUIRE(pairing.contains(QStringLiteral("text: qsTr(\"Pair\")")));
    REQUIRE(pairing.contains(QStringLiteral("userName")));
    REQUIRE(pairing.contains(QStringLiteral("deviceName")));
    REQUIRE_FALSE(pairing.contains(QStringLiteral("pairedContactIds[device.deviceId]")));
    REQUIRE_FALSE(pairing.contains(QStringLiteral("Pairing Code")));
}

TEST_CASE("QML: direct share requests require an explicit remote decision", "[qml][share][pairing]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!qml.isEmpty());
    REQUIRE(qml.contains(QStringLiteral("id: incomingDirectShareDialog")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Accept\")")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Don't Accept\")")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Block User\")")));
    REQUIRE(qml.contains(QStringLiteral("respondToDirectShare(")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.addUnpairedDevice(")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.removeSharedContact(")));
    REQUIRE(qml.contains(QStringLiteral("onDirectShareRequestReceived")));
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
    REQUIRE(qml.contains(QStringLiteral("property var syncController")));
    REQUIRE(qml.contains(QStringLiteral("connectDirectSharePeer(")));
    REQUIRE(qml.contains(QStringLiteral("sendDirectSharePayload(")));
    REQUIRE(qml.contains(QStringLiteral("onDirectSharePayloadReceived")));
    REQUIRE(qml.contains(QStringLiteral("kind: \"directSharePages\"")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.getSharePagesForContact(contactId)")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.applyIncomingSharedPages(contactId")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.revokeIncomingSharedPages(contactId")));
    REQUIRE(qml.contains(QStringLiteral("onSharedContactRevocationReady")));
    REQUIRE_FALSE(qml.contains(QStringLiteral("configureDirectShare(")));
    REQUIRE_FALSE(qml.contains(QStringLiteral("SyncController {")));

    const auto helloHandlerStart =
        qml.indexOf(QStringLiteral("function onPeerHelloReceived("));
    const auto helloHandlerEnd =
        qml.indexOf(QStringLiteral("function onPeerConnected("), helloHandlerStart);
    REQUIRE(helloHandlerStart >= 0);
    REQUIRE(helloHandlerEnd > helloHandlerStart);

    const auto helloHandler =
        qml.mid(helloHandlerStart, helloHandlerEnd - helloHandlerStart);
    REQUIRE(helloHandler.indexOf(QStringLiteral("root.sendPages()")) <
            helloHandler.indexOf(QStringLiteral("DataStore.saveSharedContact(")));
}

TEST_CASE("QML: page tree snapshot includes incoming share state",
          "[qml][share][pagetree][revocation]") {
    const auto pageTree =
        readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    REQUIRE(!pageTree.isEmpty());
    REQUIRE(pageTree.contains(QStringLiteral("p.shareState || \"\"")));
}

TEST_CASE("QML: incoming share revocation evicts open editor pages",
          "[qml][share][revocation]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());
    REQUIRE(main.contains(
        QStringLiteral("function handleIncomingSharedPageRevoked(pageId)")));
    REQUIRE(main.contains(
        QStringLiteral("function onIncomingSharedPageRevoked(pageId)")));
    REQUIRE(main.contains(QStringLiteral("root.navigateToPage(replacementId")));
}

TEST_CASE("QML: Share Page dialog makes sharing child pages optional", "[qml][share][main]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!qml.isEmpty());
    REQUIRE(qml.contains(QStringLiteral("property bool includeChildPages: false")));
    REQUIRE(qml.contains(QStringLiteral("objectName: \"shareIncludeChildPagesCheckBox\"")));
    REQUIRE(qml.contains(QStringLiteral("text: qsTr(\"Include child pages\")")));
    REQUIRE(qml.contains(QStringLiteral("includeChildPages: includeChildPages")));
    REQUIRE(qml.contains(QStringLiteral(
        "DataStore.setPageShareAccess(target.id, contactId, target.accessMode, !!target.includeChildPages)")));
}

TEST_CASE("QML: Share dialog stores the access mode key instead of its translated label", "[qml][share][main][i18n]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!qml.isEmpty());
    REQUIRE(qml.contains(QStringLiteral("{ value: \"edit\", text: root.shareAccessModeLabel(\"edit\") }")));
    REQUIRE(qml.contains(QStringLiteral("onActivated: shareTargetDialog.accessMode = currentValue")));
    REQUIRE_FALSE(qml.contains(QStringLiteral("accessMode = currentText")));
    REQUIRE(qml.contains(QStringLiteral("root.shareAccessModeLabel(accessMode)")));
}

TEST_CASE("QML: page links to unshared pages show a notice", "[qml][share][main]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!qml.isEmpty());
    REQUIRE(qml.contains(QStringLiteral("function openPageLink(targetPageId)")));
    REQUIRE(qml.contains(QStringLiteral("DataStore.resolvePageLink(targetPageId)")));
    REQUIRE(qml.contains(QStringLiteral("id: pageLinkNotice")));
    REQUIRE(qml.contains(QStringLiteral("This page hasn't been shared with you.")));
    REQUIRE(qml.contains(QStringLiteral("Your access to this page was revoked.")));
    REQUIRE(qml.count(QStringLiteral("root.openPageLink(targetPageId)")) == 3);
}
