#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QStringList>
#include <functional>

#include "ui/controllers/SyncOutboundCoordinator.hpp"

namespace {

bool spinUntil(const std::function<bool()>& predicate, int timeoutMs) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate()) {
        if (timer.elapsed() > timeoutMs) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    }
    return true;
}

QVariantMap page(const QString& pageId, const QString& updatedAt, const QString& markdown, const QString& hash = QString()) {
    QVariantMap value{
        {QStringLiteral("pageId"), pageId},
        {QStringLiteral("updatedAt"), updatedAt},
        {QStringLiteral("contentMarkdown"), markdown},
    };
    if (!hash.isEmpty()) {
        value.insert(QStringLiteral("contentHash"), hash);
    }
    return value;
}

QVariantMap deletedPage(const QString& pageId, const QString& deletedAt) {
    return {
        {QStringLiteral("pageId"), pageId},
        {QStringLiteral("deletedAt"), deletedAt},
    };
}

QVariantMap attachment(const QString& attachmentId, const QString& updatedAt) {
    return {
        {QStringLiteral("attachmentId"), attachmentId},
        {QStringLiteral("updatedAt"), updatedAt},
    };
}

class FakeSyncStore final : public QObject {
    Q_OBJECT

public:
    QVariantList pages_for_sync;
    QVariantList pending_pages_for_sync;
    QVariantList marked_pending_pages;
    QVariantList pages_for_sync_since;
    QVariantList deleted_pages_for_sync;
    QVariantList deleted_pages_for_sync_since;
    QVariantList notebooks_for_sync;
    QVariantList notebooks_for_sync_since;
    QVariantList deleted_notebooks_for_sync;
    QVariantList deleted_notebooks_for_sync_since;
    QVariantList attachments_for_sync;
    QVariantList attachments_for_sync_since;
    QVariantList page_manifest;
    QVariantList attachment_manifest;
    QVariantList pages_for_sync_filtered;
    QVariantList attachments_for_sync_filtered;
    QVariantList attachments_by_ids;
    bool use_default_delta_response = false;
    QString last_pages_cursor_at;
    QString last_pages_cursor_id;
    int get_pages_for_sync_since_calls = 0;
    QString last_deleted_pages_cursor_at;

    Q_INVOKABLE QVariantList getPagesForSync() { return pages_for_sync; }
    Q_INVOKABLE QVariantList getPendingPagesForSync() { return pending_pages_for_sync; }
    Q_INVOKABLE void markPendingPagesSynced(const QVariantList& pages) { marked_pending_pages = pages; }
    Q_INVOKABLE QVariantList getDeletedPagesForSync() { return deleted_pages_for_sync; }
    Q_INVOKABLE QVariantList getNotebooksForSync() { return notebooks_for_sync; }
    Q_INVOKABLE QVariantList getDeletedNotebooksForSync() { return deleted_notebooks_for_sync; }
    Q_INVOKABLE QVariantList getAttachmentsForSync() { return attachments_for_sync; }
    Q_INVOKABLE QVariantList getPageManifest() { return page_manifest; }
    Q_INVOKABLE QVariantList getAttachmentManifest() { return attachment_manifest; }
    Q_INVOKABLE QVariantList getPagesForSyncFiltered(const QVariantList&) { return pages_for_sync_filtered; }
    Q_INVOKABLE QVariantList getAttachmentsForSyncFiltered(const QVariantList&) { return attachments_for_sync_filtered; }
    Q_INVOKABLE QVariantList getAttachmentsByIds(const QVariantList&) { return attachments_by_ids; }

    Q_INVOKABLE QVariantList getPagesForSyncSince(const QString& cursorAt, const QString& cursorId) {
        ++get_pages_for_sync_since_calls;
        last_pages_cursor_at = cursorAt;
        last_pages_cursor_id = cursorId;
        if (!pages_for_sync_since.isEmpty()) {
            return pages_for_sync_since;
        }
        if (use_default_delta_response && cursorAt < QStringLiteral("2026-01-01 00:00:02.000")) {
            return {
                page(QStringLiteral("page-b"),
                     QStringLiteral("2026-01-01 00:00:02.000"),
                     QStringLiteral("Bravo"))
            };
        }
        return {};
    }

    Q_INVOKABLE QVariantList getDeletedPagesForSyncSince(const QString& cursorAt, const QString&) {
        last_deleted_pages_cursor_at = cursorAt;
        return deleted_pages_for_sync_since;
    }

    Q_INVOKABLE QVariantList getNotebooksForSyncSince(const QString&, const QString&) {
        return notebooks_for_sync_since;
    }

    Q_INVOKABLE QVariantList getDeletedNotebooksForSyncSince(const QString&, const QString&) {
        return deleted_notebooks_for_sync_since;
    }

    Q_INVOKABLE QVariantList getAttachmentsForSyncSince(const QString&, const QString&) {
        return attachments_for_sync_since;
    }
};

class TestSyncOutboundCoordinator final : public zinc::ui::SyncOutboundCoordinator {
    Q_OBJECT

public:
    using SyncOutboundCoordinator::SyncOutboundCoordinator;

    void setNowMs(qint64 value) {
        now_ms_ = value;
    }

protected:
    qint64 currentTimeMs() const override {
        return now_ms_;
    }

private:
    qint64 now_ms_ = 0;
};

QVariantMap parsePayload(const QString& json) {
    return QJsonDocument::fromJson(json.toUtf8()).object().toVariantMap();
}

// Total entries in `field` across every payload the spy captured (sends may be chunked).
int sentCount(const QSignalSpy& spy, const QString& field) {
    int total = 0;
    for (const auto& args : spy) {
        total += parsePayload(args.at(0).toString()).value(field).toList().size();
    }
    return total;
}

void configureCoordinator(TestSyncOutboundCoordinator& coordinator, FakeSyncStore& store) {
    coordinator.setDataStore(&store);
    coordinator.setWorkspaceId(QStringLiteral("workspace-1"));
    coordinator.setSyncing(true);
    coordinator.setPeerCount(1);
    coordinator.setLocalAutoSyncEnabled(true);
    coordinator.setRemoteAutoSyncEnabled(true);
}

} // namespace

TEST_CASE("SyncOutboundCoordinator: local edit schedules outbound send", "[qml][sync]") {
    FakeSyncStore store;
    store.pending_pages_for_sync = {
        page(QStringLiteral("page-1"),
             QStringLiteral("2026-01-01 00:00:01.000"),
             QStringLiteral("Hello"))
    };

    TestSyncOutboundCoordinator coordinator;
    coordinator.setNowMs(1000);
    configureCoordinator(coordinator, store);

    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.notifyLocalContentChanged();
    coordinator.flushPendingSend();

    REQUIRE(sendSpy.count() == 1);
    const auto payload = parsePayload(sendSpy.at(0).at(0).toString());
    REQUIRE(payload.value(QStringLiteral("full")).toBool() == false);
    REQUIRE(payload.value(QStringLiteral("pages")).toList().size() == 1);
}

TEST_CASE("SyncOutboundCoordinator: rejected content patch triggers manifest resync", "[qml][sync]") {
    FakeSyncStore store;
    store.page_manifest = {
        QVariantMap{
            {QStringLiteral("pageId"), QStringLiteral("page-1")},
            {QStringLiteral("updatedAt"), QStringLiteral("2026-01-01 00:00:01.000")},
            {QStringLiteral("contentHash"), QStringLiteral("hash-1")},
        }
    };

    TestSyncOutboundCoordinator coordinator;
    coordinator.setNowMs(1000);
    configureCoordinator(coordinator, store);

    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.handleContentPatchRejected();

    REQUIRE(sendSpy.count() == 1);
    const auto payload = parsePayload(sendSpy.at(0).at(0).toString());
    REQUIRE(payload.value(QStringLiteral("manifestOnly")).toBool() == true);
    REQUIRE(payload.value(QStringLiteral("pageManifest")).toList().size() == 1);
}

TEST_CASE("SyncOutboundCoordinator: manual sync forces send path", "[qml][sync]") {
    FakeSyncStore store;
    store.pending_pages_for_sync = {
        page(QStringLiteral("page-1"),
             QStringLiteral("2026-01-01 00:00:01.000"),
             QStringLiteral("Hello"))
    };

    TestSyncOutboundCoordinator coordinator;
    coordinator.setNowMs(1000);
    configureCoordinator(coordinator, store);
    coordinator.setLocalAutoSyncEnabled(false);

    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.requestManualSync();
    coordinator.flushPendingSend();

    REQUIRE(sendSpy.count() == 1);
}

TEST_CASE("SyncOutboundCoordinator: no-op delta produces no send", "[qml][sync]") {
    FakeSyncStore store;

    TestSyncOutboundCoordinator coordinator;
    coordinator.setNowMs(1000);
    configureCoordinator(coordinator, store);

    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.notifyLocalContentChanged();
    coordinator.flushPendingSend();

    REQUIRE(sendSpy.count() == 0);
}

TEST_CASE("SyncOutboundCoordinator: reconnect within delta window sends delta", "[qml][sync]") {
    FakeSyncStore store;
    store.page_manifest = {
        page(QStringLiteral("page-1"),
             QStringLiteral("2026-01-01 00:00:01.000"),
             QStringLiteral("Hello"),
             QStringLiteral("hash-a"))
    };
    store.pending_pages_for_sync = {
        page(QStringLiteral("page-2"),
             QStringLiteral("2026-01-01 00:00:02.000"),
             QStringLiteral("Delta"))
    };

    TestSyncOutboundCoordinator coordinator;
    configureCoordinator(coordinator, store);
    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.setNowMs(1000);
    coordinator.handlePeerConnected(QStringLiteral("peer-1"));
    REQUIRE(sendSpy.count() == 1);
    REQUIRE(parsePayload(sendSpy.at(0).at(0).toString()).value(QStringLiteral("manifestOnly")).toBool());

    sendSpy.clear();
    coordinator.setNowMs(2000);
    coordinator.handlePeerConnected(QStringLiteral("peer-1"));
    REQUIRE(sendSpy.count() == 1);
    const auto payload = parsePayload(sendSpy.at(0).at(0).toString());
    REQUIRE(payload.value(QStringLiteral("manifestOnly")).toBool() == false);
    REQUIRE(payload.value(QStringLiteral("pages")).toList().size() == 1);
}

TEST_CASE("SyncOutboundCoordinator: reconnect outside delta window sends manifest", "[qml][sync]") {
    FakeSyncStore store;
    store.page_manifest = {
        page(QStringLiteral("page-1"),
             QStringLiteral("2026-01-01 00:00:01.000"),
             QStringLiteral("Hello"),
             QStringLiteral("hash-a"))
    };

    TestSyncOutboundCoordinator coordinator;
    configureCoordinator(coordinator, store);
    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.setNowMs(1000);
    coordinator.handlePeerConnected(QStringLiteral("peer-1"));
    REQUIRE(sendSpy.count() == 1);

    sendSpy.clear();
    coordinator.setNowMs(20000);
    coordinator.handlePeerConnected(QStringLiteral("peer-1"));
    REQUIRE(sendSpy.count() == 1);
    REQUIRE(parsePayload(sendSpy.at(0).at(0).toString()).value(QStringLiteral("manifestOnly")).toBool());
}

TEST_CASE("SyncOutboundCoordinator: manifest-filtered full send advances cursors using local manifest state", "[qml][sync]") {
    FakeSyncStore store;
    store.page_manifest = {
        page(QStringLiteral("page-a"),
             QStringLiteral("2026-01-01 00:00:01.000"),
             QStringLiteral("Alpha"),
             QStringLiteral("hash-a")),
        page(QStringLiteral("page-b"),
             QStringLiteral("2026-01-01 00:00:02.000"),
             QStringLiteral("Bravo"),
             QStringLiteral("hash-b"))
    };
    store.attachment_manifest = {
        attachment(QStringLiteral("attachment-a"), QStringLiteral("2026-01-01 00:00:03.000"))
    };
    store.pages_for_sync_filtered = {
        page(QStringLiteral("page-a"),
             QStringLiteral("2026-01-01 00:00:01.000"),
             QStringLiteral("Alpha"),
             QStringLiteral("hash-a"))
    };

    TestSyncOutboundCoordinator coordinator;
    coordinator.setNowMs(1000);
    configureCoordinator(coordinator, store);
    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.handlePeerConnected(QStringLiteral("peer-1"));
    sendSpy.clear();

    coordinator.handlePeerManifestReceived({
        {QStringLiteral("pageManifest"), QVariantList{
             QVariantMap{
                 {QStringLiteral("pageId"), QStringLiteral("page-b")},
                 {QStringLiteral("contentHash"), QStringLiteral("hash-b")}
             }
         }},
        {QStringLiteral("attachmentManifest"), QVariantList{}},
    });
    REQUIRE(sendSpy.count() == 1);

    sendSpy.clear();
    coordinator.notifyLocalContentChanged();
    coordinator.flushPendingSend();
    REQUIRE(sendSpy.count() == 0);
    REQUIRE(store.get_pages_for_sync_since_calls == 0);
}

TEST_CASE("SyncOutboundCoordinator: delta send includes newly referenced attachments", "[qml][sync]") {
    FakeSyncStore store;
    store.pending_pages_for_sync = {
        page(QStringLiteral("page-1"),
             QStringLiteral("2026-01-01 00:00:01.000"),
             QStringLiteral("![img](image://attachments/11111111-1111-1111-1111-111111111111)"))
    };
    store.attachments_by_ids = {
        attachment(QStringLiteral("11111111-1111-1111-1111-111111111111"),
                   QStringLiteral("2026-01-01 00:00:01.000"))
    };

    TestSyncOutboundCoordinator coordinator;
    coordinator.setNowMs(1000);
    configureCoordinator(coordinator, store);
    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.notifyLocalContentChanged();
    coordinator.flushPendingSend();

    REQUIRE(sendSpy.count() >= 1);
    bool sentAttachments = false;
    for (int i = 0; i < sendSpy.count(); ++i) {
        const auto payload = parsePayload(sendSpy.at(i).at(0).toString());
        if (!payload.value(QStringLiteral("attachments")).toList().isEmpty()) {
            sentAttachments = true;
            break;
        }
    }
    REQUIRE(sentAttachments);
}

TEST_CASE("SyncOutboundCoordinator: live send uses pending page patch and marks it synced", "[qml][sync]") {
    FakeSyncStore store;
    QVariantMap pending = page(QStringLiteral("page-1"),
                               QStringLiteral("2026-01-01 00:00:02.000"),
                               QString());
    pending.remove(QStringLiteral("contentMarkdown"));
    pending.insert(QStringLiteral("contentPatch"), QStringLiteral("{\"ins\":[[1,[\"changed\"]]],\"del\":[]}"));
    pending.insert(QStringLiteral("baseUpdatedAt"), QStringLiteral("2026-01-01 00:00:01.000"));
    store.pending_pages_for_sync = {
        pending
    };

    TestSyncOutboundCoordinator coordinator;
    coordinator.setNowMs(1000);
    configureCoordinator(coordinator, store);
    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.notifyLocalContentChanged();
    coordinator.flushPendingSend();

    REQUIRE(sendSpy.count() == 1);
    const auto payload = parsePayload(sendSpy.at(0).at(0).toString());
    const auto sentPage = payload.value(QStringLiteral("pages")).toList().constFirst().toMap();
    REQUIRE(sentPage.contains(QStringLiteral("contentPatch")));
    REQUIRE_FALSE(sentPage.contains(QStringLiteral("contentMarkdown")));
    REQUIRE(store.marked_pending_pages.size() == 1);
    REQUIRE(store.get_pages_for_sync_since_calls == 0);
}

TEST_CASE("SyncOutboundCoordinator: remote apply suppresses immediate resend", "[qml][sync]") {
    FakeSyncStore store;
    store.pending_pages_for_sync = {
        page(QStringLiteral("page-1"),
             QStringLiteral("2026-01-01 00:00:01.000"),
             QStringLiteral("Hello"))
    };

    TestSyncOutboundCoordinator coordinator;
    configureCoordinator(coordinator, store);
    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.setNowMs(1000);
    coordinator.noteIncomingSnapshotsApplied();
    coordinator.notifyLocalContentChanged();
    coordinator.flushPendingSend();
    REQUIRE(sendSpy.count() == 0);

    coordinator.setNowMs(2001);
    coordinator.notifyLocalContentChanged();
    coordinator.flushPendingSend();
    REQUIRE(sendSpy.count() == 1);
}

TEST_CASE("SyncOutboundCoordinator: remote apply cancels queued autosync send", "[qml][sync]") {
    FakeSyncStore store;
    store.pending_pages_for_sync = {
        page(QStringLiteral("page-1"),
             QStringLiteral("2026-01-01 00:00:01.000"),
             QStringLiteral("Hello"))
    };

    TestSyncOutboundCoordinator coordinator;
    configureCoordinator(coordinator, store);
    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.setNowMs(1000);
    coordinator.notifyLocalContentChanged();
    coordinator.noteIncomingSnapshotsApplied();
    coordinator.flushPendingSend();

    REQUIRE(sendSpy.count() == 0);
}

TEST_CASE("SyncOutboundCoordinator: rate-limited manual send survives remote echo suppression", "[qml][sync]") {
    FakeSyncStore store;
    store.pending_pages_for_sync = {
        page(QStringLiteral("page-1"),
             QStringLiteral("2026-01-01 00:00:01.000"),
             QStringLiteral("Hello"))
    };

    TestSyncOutboundCoordinator coordinator;
    configureCoordinator(coordinator, store);
    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.setNowMs(1000);
    coordinator.requestManualSync();
    REQUIRE(sendSpy.count() == 1);

    sendSpy.clear();
    coordinator.setNowMs(1001);
    coordinator.noteIncomingSnapshotsApplied();
    store.pending_pages_for_sync = {
        page(QStringLiteral("page-1"),
             QStringLiteral("2026-01-01 00:00:02.000"),
             QStringLiteral("Hello again"))
    };
    coordinator.requestManualSync();
    coordinator.setNowMs(1280);
    coordinator.flushPendingSend();

    REQUIRE(sendSpy.count() == 1);
}

TEST_CASE("SyncOutboundCoordinator: local edit inside the echo window is sent when the window ends", "[qml][sync][perf]") {
    FakeSyncStore store;
    store.pending_pages_for_sync = {
        page(QStringLiteral("page-1"),
             QStringLiteral("2026-01-01 00:00:01.000"),
             QStringLiteral("Hello"))
    };

    TestSyncOutboundCoordinator coordinator;
    configureCoordinator(coordinator, store);
    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.setNowMs(1000);
    coordinator.noteIncomingSnapshotsApplied();
    coordinator.notifyLocalContentChanged();
    coordinator.flushPendingSend();
    REQUIRE(sendSpy.count() == 0);

    // No further local edit: the deferred send must still go out once the window has passed.
    coordinator.setNowMs(1901);
    coordinator.flushPendingSend();
    REQUIRE(sendSpy.count() == 1);
}

TEST_CASE("SyncOutboundCoordinator: queued send interrupted by a remote apply is deferred, not dropped", "[qml][sync][perf]") {
    FakeSyncStore store;
    store.pending_pages_for_sync = {
        page(QStringLiteral("page-1"),
             QStringLiteral("2026-01-01 00:00:01.000"),
             QStringLiteral("Hello"))
    };

    TestSyncOutboundCoordinator coordinator;
    configureCoordinator(coordinator, store);
    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.setNowMs(1000);
    coordinator.notifyLocalContentChanged();
    coordinator.noteIncomingSnapshotsApplied();
    coordinator.flushPendingSend();
    REQUIRE(sendSpy.count() == 0);

    coordinator.setNowMs(1901);
    coordinator.flushPendingSend();
    REQUIRE(sendSpy.count() == 1);
}

TEST_CASE("SyncOutboundCoordinator: deletions the peer already has are not re-sent on connect", "[qml][sync][perf]") {
    const QVariantList deletions{
        deletedPage(QStringLiteral("gone-1"), QStringLiteral("2026-01-01 00:00:01.000")),
        deletedPage(QStringLiteral("gone-2"), QStringLiteral("2026-01-01 00:00:02.000")),
    };
    const QVariantList deletedNotebooks{
        QVariantMap{{QStringLiteral("notebookId"), QStringLiteral("nb-gone")},
                    {QStringLiteral("deletedAt"), QStringLiteral("2026-01-01 00:00:03.000")}},
    };

    // The peer advertises its deletion sets in the manifest it sends on connect.
    const auto peerManifestFor = [&](const QVariantList& peerDeletions) {
        FakeSyncStore peerStore;
        peerStore.deleted_pages_for_sync = peerDeletions;
        peerStore.deleted_notebooks_for_sync = deletedNotebooks;
        TestSyncOutboundCoordinator peer;
        configureCoordinator(peer, peerStore);
        QSignalSpy peerSpy(&peer, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);
        peer.handlePeerConnected(QStringLiteral("local"));
        REQUIRE(peerSpy.count() == 1);
        return parsePayload(peerSpy.at(0).at(0).toString());
    };

    FakeSyncStore store;
    store.deleted_pages_for_sync = deletions;
    store.deleted_notebooks_for_sync = deletedNotebooks;
    TestSyncOutboundCoordinator coordinator;
    coordinator.setNowMs(1000);
    configureCoordinator(coordinator, store);
    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.handlePeerConnected(QStringLiteral("peer-1"));
    sendSpy.clear();
    coordinator.handlePeerManifestReceived(peerManifestFor(deletions));
    REQUIRE(sentCount(sendSpy, QStringLiteral("deletedPages")) == 0);
    REQUIRE(sentCount(sendSpy, QStringLiteral("deletedNotebooks")) == 0);

    // The delta cursor still advances, so the next live send does not re-send every deletion.
    coordinator.notifyLocalContentChanged();
    coordinator.flushPendingSend();
    REQUIRE(store.last_deleted_pages_cursor_at == QStringLiteral("2026-01-01 00:00:02.000"));

    // A peer missing a deletion gets the full list.
    coordinator.handlePeerConnected(QStringLiteral("peer-2"));
    sendSpy.clear();
    coordinator.handlePeerManifestReceived(peerManifestFor(QVariantList{deletions.first()}));
    REQUIRE(sentCount(sendSpy, QStringLiteral("deletedPages")) == 2);
    REQUIRE(sentCount(sendSpy, QStringLiteral("deletedNotebooks")) == 0);

    // A peer that predates deletion digests also gets the full lists.
    coordinator.handlePeerConnected(QStringLiteral("peer-3"));
    sendSpy.clear();
    coordinator.handlePeerManifestReceived({
        {QStringLiteral("pageManifest"), QVariantList{}},
        {QStringLiteral("attachmentManifest"), QVariantList{}},
    });
    REQUIRE(sentCount(sendSpy, QStringLiteral("deletedPages")) == 2);
    REQUIRE(sentCount(sendSpy, QStringLiteral("deletedNotebooks")) == 1);
}

TEST_CASE("SyncOutboundCoordinator: fallback mode sends continuous edits at least every 250 ms", "[qml][sync][perf]") {
    FakeSyncStore store;
    store.pending_pages_for_sync = {
        page(QStringLiteral("page-1"),
             QStringLiteral("2026-01-01 00:00:01.000"),
             QStringLiteral("Hello"))
    };

    TestSyncOutboundCoordinator coordinator;
    configureCoordinator(coordinator, store);
    coordinator.setRemoteAutoSyncEnabled(false);
    QSignalSpy sendSpy(&coordinator, &zinc::ui::SyncOutboundCoordinator::sendPageSnapshotRequested);

    coordinator.setNowMs(1000);
    coordinator.notifyLocalContentChanged();
    coordinator.flushPendingSend();
    REQUIRE(sendSpy.count() == 1);

    coordinator.setNowMs(1250);
    coordinator.notifyLocalContentChanged();
    coordinator.flushPendingSend();
    REQUIRE(sendSpy.count() == 2);
}

#include "test_sync_outbound_coordinator.moc"
