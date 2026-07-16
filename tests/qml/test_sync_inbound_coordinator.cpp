#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QSignalSpy>
#include <QStringList>
#include <functional>

#include "ui/controllers/SyncController.hpp"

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

QJsonObject makeSnapshot(const QJsonArray& pages,
                         const QJsonArray& attachments = {},
                         const QJsonArray& deletedPages = {},
                         const QJsonArray& notebooks = {},
                         const QJsonArray& deletedNotebooks = {},
                         const QJsonArray& blocks = {}) {
    return QJsonObject{
        {QStringLiteral("pages"), pages},
        {QStringLiteral("attachments"), attachments},
        {QStringLiteral("deletedPages"), deletedPages},
        {QStringLiteral("notebooks"), notebooks},
        {QStringLiteral("deletedNotebooks"), deletedNotebooks},
        {QStringLiteral("blocks"), blocks},
    };
}

class RecordingApplyStore final : public QObject {
    Q_OBJECT

public:
    QStringList calls;
    QVariantList applied_pages;
    int page_apply_calls = 0;

    Q_INVOKABLE void applyAttachmentUpdates(const QVariantList& attachments) {
        record(QStringLiteral("attachments"), attachments);
    }

    Q_INVOKABLE void applyPageUpdates(const QVariantList& pages) {
        page_apply_calls += 1;
        applied_pages.append(pages);
        record(QStringLiteral("pages"), pages);
    }

    Q_INVOKABLE void applyDeletedPageUpdates(const QVariantList& deletedPages) {
        record(QStringLiteral("deletedPages"), deletedPages);
    }

    Q_INVOKABLE void applyNotebookUpdates(const QVariantList& notebooks) {
        record(QStringLiteral("notebooks"), notebooks);
    }

    Q_INVOKABLE void applyDeletedNotebookUpdates(const QVariantList& deletedNotebooks) {
        record(QStringLiteral("deletedNotebooks"), deletedNotebooks);
    }

    Q_INVOKABLE void applyBlockUpdates(const QVariantList& blocks) {
        record(QStringLiteral("blocks"), blocks);
    }

private:
    void record(const QString& category, const QVariantList& batch) {
        if (batch.isEmpty()) {
            calls.append(category + QStringLiteral(":"));
            return;
        }
        for (const auto& value : batch) {
            const auto item = value.toMap();
            const auto id =
                item.value(QStringLiteral("id")).toString() +
                item.value(QStringLiteral("pageId")).toString() +
                item.value(QStringLiteral("attachmentId")).toString() +
                item.value(QStringLiteral("notebookId")).toString() +
                item.value(QStringLiteral("blockId")).toString();
            calls.append(category + QStringLiteral(":") + id);
        }
    }
};

bool invokeIncomingSnapshot(zinc::ui::SyncController& controller,
                            const QByteArray& payload,
                            const QJsonObject& parsed) {
    return QMetaObject::invokeMethod(
        &controller,
        "handleIncomingPageSnapshot",
        Qt::DirectConnection,
        Q_ARG(QByteArray, payload),
        Q_ARG(QJsonObject, parsed));
}

} // namespace

TEST_CASE("SyncController: inbound batches coalesce into one apply cycle", "[qml][sync]") {
    zinc::ui::SyncController controller;
    RecordingApplyStore store;
    controller.setDataStore(&store);

    QSignalSpy appliedSpy(&controller, &zinc::ui::SyncController::incomingSnapshotsApplied);

    const auto snapshot1 = makeSnapshot(
        QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("page-1")}}},
        QJsonArray{QJsonObject{{QStringLiteral("attachmentId"), QStringLiteral("attachment-1")}}});
    const auto snapshot2 = makeSnapshot(
        QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("page-2")}}},
        QJsonArray{QJsonObject{{QStringLiteral("attachmentId"), QStringLiteral("attachment-2")}}});

    REQUIRE(invokeIncomingSnapshot(controller, QByteArrayLiteral("{}"), snapshot1));
    REQUIRE(invokeIncomingSnapshot(controller, QByteArrayLiteral("{}"), snapshot2));
    REQUIRE(controller.applyingIncomingSnapshots());

    REQUIRE(spinUntil([&appliedSpy]() { return appliedSpy.count() == 1; }, 1000));
    REQUIRE_FALSE(controller.applyingIncomingSnapshots());
    REQUIRE(appliedSpy.count() == 1);
    REQUIRE(store.calls == QStringList{
        QStringLiteral("attachments:attachment-1"),
        QStringLiteral("attachments:attachment-2"),
        QStringLiteral("pages:page-1"),
        QStringLiteral("pages:page-2"),
    });
    REQUIRE(store.page_apply_calls == 1);
}

TEST_CASE("SyncController: pending inbound state clears when the store is detached", "[qml][sync]") {
    zinc::ui::SyncController controller;
    RecordingApplyStore store;
    controller.setDataStore(&store);

    const auto snapshot = makeSnapshot(
        QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("page-1")}}});
    REQUIRE(invokeIncomingSnapshot(controller, QByteArrayLiteral("{}"), snapshot));
    REQUIRE(controller.applyingIncomingSnapshots());

    controller.setDataStore(nullptr);
    REQUIRE(spinUntil([&controller]() { return !controller.applyingIncomingSnapshots(); }, 1000));
    REQUIRE(store.calls.isEmpty());
}

TEST_CASE("SyncController: inbound page updates keep only latest pending update per page", "[qml][sync]") {
    zinc::ui::SyncController controller;
    RecordingApplyStore store;
    controller.setDataStore(&store);

    QSignalSpy appliedSpy(&controller, &zinc::ui::SyncController::incomingSnapshotsApplied);

    const auto snapshot1 = makeSnapshot(QJsonArray{QJsonObject{
        {QStringLiteral("pageId"), QStringLiteral("page-1")},
        {QStringLiteral("updatedAt"), QStringLiteral("2026-01-01 00:00:01.000")},
        {QStringLiteral("contentMarkdown"), QStringLiteral("A")},
    }});
    const auto snapshot2 = makeSnapshot(QJsonArray{QJsonObject{
        {QStringLiteral("pageId"), QStringLiteral("page-1")},
        {QStringLiteral("updatedAt"), QStringLiteral("2026-01-01 00:00:02.000")},
        {QStringLiteral("contentMarkdown"), QStringLiteral("AB")},
    }});

    REQUIRE(invokeIncomingSnapshot(controller, QByteArrayLiteral("{}"), snapshot1));
    REQUIRE(invokeIncomingSnapshot(controller, QByteArrayLiteral("{}"), snapshot2));

    REQUIRE(spinUntil([&appliedSpy]() { return appliedSpy.count() == 1; }, 1000));
    REQUIRE(store.calls == QStringList{QStringLiteral("pages:page-1")});
    REQUIRE(store.page_apply_calls == 1);
    REQUIRE(store.applied_pages.size() == 1);

    const auto page = store.applied_pages.constFirst().toMap();
    REQUIRE(page.value(QStringLiteral("updatedAt")).toString() == QStringLiteral("2026-01-01 00:00:02.000"));
    REQUIRE(page.value(QStringLiteral("contentMarkdown")).toString() == QStringLiteral("AB"));
}

TEST_CASE("SyncController: inbound content patches preserve pending order", "[qml][sync]") {
    zinc::ui::SyncController controller;
    RecordingApplyStore store;
    controller.setDataStore(&store);

    QSignalSpy appliedSpy(&controller, &zinc::ui::SyncController::incomingSnapshotsApplied);

    const auto snapshot1 = makeSnapshot(QJsonArray{QJsonObject{
        {QStringLiteral("pageId"), QStringLiteral("page-1")},
        {QStringLiteral("updatedAt"), QStringLiteral("2026-01-01 00:00:01.000")},
        {QStringLiteral("contentPatch"), QStringLiteral("patch-1")},
    }});
    const auto snapshot2 = makeSnapshot(QJsonArray{QJsonObject{
        {QStringLiteral("pageId"), QStringLiteral("page-1")},
        {QStringLiteral("updatedAt"), QStringLiteral("2026-01-01 00:00:02.000")},
        {QStringLiteral("contentPatch"), QStringLiteral("patch-2")},
    }});

    REQUIRE(invokeIncomingSnapshot(controller, QByteArrayLiteral("{}"), snapshot1));
    REQUIRE(invokeIncomingSnapshot(controller, QByteArrayLiteral("{}"), snapshot2));

    REQUIRE(spinUntil([&appliedSpy]() { return appliedSpy.count() == 1; }, 1000));
    REQUIRE(store.calls == QStringList{
        QStringLiteral("pages:page-1"),
        QStringLiteral("pages:page-1"),
    });
    REQUIRE(store.page_apply_calls == 1);
    REQUIRE(store.applied_pages.size() == 2);

    const auto firstPage = store.applied_pages.at(0).toMap();
    const auto secondPage = store.applied_pages.at(1).toMap();
    REQUIRE(firstPage.value(QStringLiteral("contentPatch")).toString() == QStringLiteral("patch-1"));
    REQUIRE(secondPage.value(QStringLiteral("contentPatch")).toString() == QStringLiteral("patch-2"));
}

TEST_CASE("SyncController: inbound apply order is preserved", "[qml][sync]") {
    zinc::ui::SyncController controller;
    RecordingApplyStore store;
    controller.setDataStore(&store);

    QSignalSpy appliedSpy(&controller, &zinc::ui::SyncController::incomingSnapshotsApplied);

    const auto snapshot = makeSnapshot(
        QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("page-1")}}},
        QJsonArray{QJsonObject{{QStringLiteral("attachmentId"), QStringLiteral("attachment-1")}}},
        QJsonArray{QJsonObject{{QStringLiteral("pageId"), QStringLiteral("deleted-page-1")}}},
        QJsonArray{QJsonObject{{QStringLiteral("notebookId"), QStringLiteral("notebook-1")}}},
        QJsonArray{QJsonObject{{QStringLiteral("notebookId"), QStringLiteral("deleted-notebook-1")}}},
        QJsonArray{QJsonObject{{QStringLiteral("blockId"), QStringLiteral("block-1")}}});

    REQUIRE(invokeIncomingSnapshot(controller, QByteArrayLiteral("{}"), snapshot));
    REQUIRE(spinUntil([&appliedSpy]() { return appliedSpy.count() == 1; }, 1000));

    REQUIRE(store.calls == QStringList{
        QStringLiteral("attachments:attachment-1"),
        QStringLiteral("pages:page-1"),
        QStringLiteral("deletedPages:deleted-page-1"),
        QStringLiteral("notebooks:notebook-1"),
        QStringLiteral("deletedNotebooks:deleted-notebook-1"),
        QStringLiteral("blocks:block-1"),
    });
}

TEST_CASE("SyncController: invalid payload does not queue apply", "[qml][sync]") {
    zinc::ui::SyncController controller;
    RecordingApplyStore store;
    controller.setDataStore(&store);

    QSignalSpy appliedSpy(&controller, &zinc::ui::SyncController::incomingSnapshotsApplied);

    const QByteArray payload = QByteArrayLiteral("{\"pages\":");
    REQUIRE(invokeIncomingSnapshot(controller, payload, QJsonObject{}));

    QCoreApplication::processEvents(QEventLoop::AllEvents, 100);

    REQUIRE(appliedSpy.count() == 0);
    REQUIRE(store.calls.isEmpty());
}

TEST_CASE("SyncController: manifest-only payload does not queue apply", "[qml][sync]") {
    zinc::ui::SyncController controller;
    RecordingApplyStore store;
    controller.setDataStore(&store);

    QSignalSpy appliedSpy(&controller, &zinc::ui::SyncController::incomingSnapshotsApplied);
    QSignalSpy manifestSpy(&controller, &zinc::ui::SyncController::peerManifestReceived);

    const QJsonObject manifest{
        {QStringLiteral("manifestOnly"), true},
        {QStringLiteral("pageManifest"), QJsonArray{QJsonObject{{QStringLiteral("pageId"), QStringLiteral("page-1")}}}},
        {QStringLiteral("attachmentManifest"), QJsonArray{QJsonObject{{QStringLiteral("attachmentId"), QStringLiteral("attachment-1")}}}},
    };

    REQUIRE(invokeIncomingSnapshot(controller, QByteArrayLiteral("{}"), manifest));

    REQUIRE(manifestSpy.count() == 1);
    REQUIRE(appliedSpy.count() == 0);
    REQUIRE(store.calls.isEmpty());
}

TEST_CASE("SyncController: manifest-only payload is parsed off-thread", "[qml][sync]") {
    zinc::ui::SyncController controller;
    RecordingApplyStore store;
    controller.setDataStore(&store);

    QSignalSpy appliedSpy(&controller, &zinc::ui::SyncController::incomingSnapshotsApplied);
    QSignalSpy manifestSpy(&controller, &zinc::ui::SyncController::peerManifestReceived);

    const auto manifest = QJsonObject{
        {QStringLiteral("manifestOnly"), true},
        {QStringLiteral("pageManifest"), QJsonArray{QJsonObject{{QStringLiteral("pageId"), QStringLiteral("page-1")}}}},
        {QStringLiteral("attachmentManifest"), QJsonArray{QJsonObject{{QStringLiteral("attachmentId"), QStringLiteral("attachment-1")}}}},
        {QStringLiteral("pages"), QJsonArray{}},
    };
    const auto payload = QJsonDocument(manifest).toJson(QJsonDocument::Compact);

    REQUIRE(invokeIncomingSnapshot(controller, payload, QJsonObject{}));
    REQUIRE(manifestSpy.count() == 0);
    REQUIRE(spinUntil([&manifestSpy]() { return manifestSpy.count() == 1; }, 1000));
    REQUIRE(appliedSpy.count() == 0);
    REQUIRE(store.calls.isEmpty());
}

#include "test_sync_inbound_coordinator.moc"
