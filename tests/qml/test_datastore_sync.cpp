#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QObject>
#include <QString>
#include <QScopeGuard>
#include <QSettings>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantList>
#include <QVariantMap>
#include <QDateTime>
#include <QCryptographicHash>
#include <QSet>
#include <algorithm>

#include "ui/DataStore.hpp"
#include "ui/MarkdownBlocks.hpp"
#include "ui/PageSyncDelta.hpp"
#include "ui/TextDiff.hpp"

namespace {

constexpr auto kDefaultGettingStartedId = "default-getting-started";
constexpr auto kDefaultProjectsId = "default-projects";
constexpr auto kDefaultWorkProjectId = "default-work-project";
constexpr auto kDefaultPersonalId = "default-personal";

QVariantMap makePage(const QString& pageId,
                     const QVariant& title,
                     const QString& updatedAt = QString(),
                     const QString& contentMarkdown = QString(),
                     const QString& createdBy = QString(),
                     const QString& lastUpdatedBy = QString()) {
    QVariantMap page;
    page.insert("pageId", pageId);
    page.insert("title", title);
    page.insert("parentId", "");
    page.insert("depth", 0);
    page.insert("sortOrder", 0);
    if (!updatedAt.isEmpty()) {
        page.insert("updatedAt", updatedAt);
    }
    if (!contentMarkdown.isEmpty()) {
        page.insert("contentMarkdown", contentMarkdown);
    }
    if (!createdBy.isEmpty()) {
        page.insert("createdBy", createdBy);
    }
    if (!lastUpdatedBy.isEmpty()) {
        page.insert("lastUpdatedBy", lastUpdatedBy);
    }
    return page;
}

QString titleForPage(zinc::ui::DataStore& store, const QString& pageId) {
    const auto pages = store.getAllPages();
    for (const auto& entry : pages) {
        const auto page = entry.toMap();
        if (page.value("pageId").toString() == pageId) {
            return page.value("title").toString();
        }
    }
    return {};
}

QString updatedAtForPage(zinc::ui::DataStore& store, const QString& pageId) {
    const auto pages = store.getPagesForSync();
    for (const auto& entry : pages) {
        const auto page = entry.toMap();
        if (page.value("pageId").toString() == pageId) {
            return page.value("updatedAt").toString();
        }
    }
    return {};
}

// Mirrors the wire spec: content-only MD5 hex used by patch base validation.
QString contentMarkdownHash(const QString& content) {
    return QString::fromLatin1(
        QCryptographicHash::hash(content.toUtf8(), QCryptographicHash::Md5).toHex());
}

// The unpaired blocklist intentionally survives resetDatabase, so tests must
// clear it explicitly to stay order/run independent.
void clearUnpairedDevices(zinc::ui::DataStore& store) {
    for (const auto& entry : store.getUnpairedDevices()) {
        store.removeUnpairedDevice(entry.toMap().value(QStringLiteral("deviceId")).toString());
    }
}

QVariantMap pairedDeviceById(const QVariantList& devices, const QString& deviceId) {
    for (const auto& entry : devices) {
        const auto device = entry.toMap();
        if (device.value(QStringLiteral("deviceId")).toString() == deviceId) {
            return device;
        }
    }
    return {};
}

class SettingsKeyGuard {
public:
    explicit SettingsKeyGuard(const QString& key)
        : key_(key)
    {
        QSettings settings;
        hadOriginal_ = settings.contains(key_);
        originalValue_ = settings.value(key_);
    }

    ~SettingsKeyGuard() {
        QSettings settings;
        if (hadOriginal_) {
            settings.setValue(key_, originalValue_);
        } else {
            settings.remove(key_);
        }
    }

private:
    QString key_;
    bool hadOriginal_ = false;
    QVariant originalValue_;
};

bool deletedPagePresent(zinc::ui::DataStore& store, const QString& pageId) {
    const auto deleted = store.getDeletedPagesForSync();
    for (const auto& entry : deleted) {
        const auto row = entry.toMap();
        if (row.value("pageId").toString() == pageId) {
            return true;
        }
    }
    return false;
}

struct PageSyncCursor {
    QString updatedAt;
    QString pageId;
};

PageSyncCursor maxCursorFromPages(const QVariantList& pages) {
    PageSyncCursor cursor;
    for (const auto& entry : pages) {
        const auto page = entry.toMap();
        const auto at = page.value(QStringLiteral("updatedAt")).toString();
        const auto id = page.value(QStringLiteral("pageId")).toString();
        if (at.isEmpty() || id.isEmpty()) continue;
        if (cursor.updatedAt.isEmpty() ||
            at > cursor.updatedAt ||
            (at == cursor.updatedAt && id > cursor.pageId)) {
            cursor.updatedAt = at;
            cursor.pageId = id;
        }
    }
    return cursor;
}

class EnvVarGuard {
public:
    explicit EnvVarGuard(const QByteArray& key)
        : m_key(key), m_old(qgetenv(key.constData())), m_had(!m_old.isNull()) {}

    ~EnvVarGuard() {
        if (m_had) qputenv(m_key.constData(), m_old);
        else qunsetenv(m_key.constData());
    }

private:
    QByteArray m_key;
    QByteArray m_old;
    bool m_had;
};

} // namespace

TEST_CASE("PageSyncDelta: append text produces a round-trippable patch", "[qml][sync]") {
    const auto base = QStringLiteral("one\ntwo\nthree\nfour\nfive\nsix\nseven\neight\nnine\nten");
    const auto latest = QStringLiteral("one\ntwo\nthree\nfour\nfive\nsix\nseven\neight\nnine\nten\neleven");

    const auto delta = zinc::ui::build_page_sync_delta(
        QStringLiteral("2026-01-01 00:00:01.000"),
        base,
        QStringLiteral("2026-01-01 00:00:02.000"),
        latest);

    REQUIRE(zinc::ui::page_sync_delta_uses_patch(delta));
    REQUIRE(delta.content_markdown.isEmpty());
    REQUIRE(zinc::ui::TextDiff::applyContentPatchStatic(base, delta.content_patch) == latest);
}

TEST_CASE("PageSyncDelta: single character line edit uses inline replacement patch", "[qml][sync]") {
    const auto base = QStringLiteral("well this ins't copesethic. shit. ");
    const auto latest = QStringLiteral("well this ins't copesethic. shit. @");

    const auto delta = zinc::ui::build_page_sync_delta(
        QStringLiteral("2026-01-01 00:00:01.000"),
        base,
        QStringLiteral("2026-01-01 00:00:02.000"),
        latest);

    REQUIRE(zinc::ui::page_sync_delta_uses_patch(delta));
    REQUIRE(delta.content_patch.contains(QStringLiteral("\"rep\"")));
    REQUIRE_FALSE(delta.content_patch.contains(QStringLiteral("\"well this ins't copesethic. shit. @\"")));
    REQUIRE(zinc::ui::TextDiff::applyContentPatchStatic(base, delta.content_patch) == latest);
}

TEST_CASE("PageSyncDelta: patch larger than content falls back to full", "[qml][sync]") {
    const auto delta = zinc::ui::build_page_sync_delta(
        QStringLiteral("2026-01-01 00:00:01.000"),
        QStringLiteral("old"),
        QStringLiteral("2026-01-01 00:00:02.000"),
        QStringLiteral("new"));

    REQUIRE_FALSE(zinc::ui::page_sync_delta_uses_patch(delta));
    REQUIRE(delta.force_full);
    REQUIRE(delta.content_markdown == QStringLiteral("new"));
    REQUIRE(delta.content_patch.isEmpty());
}

TEST_CASE("PageSyncDelta: delete to empty falls back to explicit full empty content", "[qml][sync]") {
    const auto delta = zinc::ui::build_page_sync_delta(
        QStringLiteral("2026-01-01 00:00:01.000"),
        QStringLiteral("old body"),
        QStringLiteral("2026-01-01 00:00:02.000"),
        QString());

    REQUIRE_FALSE(zinc::ui::page_sync_delta_uses_patch(delta));
    REQUIRE(delta.force_full);
    REQUIRE(delta.content_markdown.isEmpty());
}

TEST_CASE("DataStore: seedDefaultPages uses old timestamps", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto seedTs = QStringLiteral("1900-01-01 00:00:00.000");
    REQUIRE(titleForPage(store, QString::fromLatin1(kDefaultGettingStartedId)) == QStringLiteral("Getting Started"));
    REQUIRE(titleForPage(store, QString::fromLatin1(kDefaultProjectsId)) == QStringLiteral("Projects"));
    REQUIRE(titleForPage(store, QString::fromLatin1(kDefaultWorkProjectId)) == QStringLiteral("Work Project"));
    REQUIRE(titleForPage(store, QString::fromLatin1(kDefaultPersonalId)) == QStringLiteral("Personal"));

    REQUIRE(updatedAtForPage(store, QString::fromLatin1(kDefaultGettingStartedId)) == seedTs);
    REQUIRE(updatedAtForPage(store, QString::fromLatin1(kDefaultProjectsId)) == seedTs);
    REQUIRE(updatedAtForPage(store, QString::fromLatin1(kDefaultWorkProjectId)) == seedTs);
    REQUIRE(updatedAtForPage(store, QString::fromLatin1(kDefaultPersonalId)) == seedTs);

    QVariantList incoming;
    incoming.append(makePage(QString::fromLatin1(kDefaultGettingStartedId),
                             QStringLiteral("Getting Started"),
                             QStringLiteral("2026-01-01 00:00:00.000"),
                             QStringLiteral("Hello")));
    store.applyPageUpdates(incoming);
    REQUIRE(store.getPageContentMarkdown(QString::fromLatin1(kDefaultGettingStartedId)) == QStringLiteral("Hello"));
}

TEST_CASE("DataStore: saveAllPages coerces null title to Untitled", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QVariantList first;
    first.append(makePage("p1", QStringLiteral("Hello")));
    store.saveAllPages(first);
    REQUIRE(titleForPage(store, "p1") == QStringLiteral("Hello"));

    QVariantList second;
    second.append(makePage("p1", QVariant()));
    store.saveAllPages(second);
    REQUIRE(titleForPage(store, "p1") == QStringLiteral("Untitled"));
}

TEST_CASE("DataStore: applyPageUpdates coerces null title to Untitled", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QVariantMap incoming = makePage("p2", QVariant(), QStringLiteral("2026-01-11 00:00:00"));
    QVariantList pages;
    pages.append(incoming);
    store.applyPageUpdates(pages);

    REQUIRE(titleForPage(store, "p2") == QStringLiteral("Untitled"));
}

TEST_CASE("DataStore: applyPageUpdates updates contentMarkdown", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto t0 = QStringLiteral("2026-01-11 00:00:00");
    const auto t1 = QStringLiteral("2026-01-11 00:00:01");

    QVariantList pages1;
    pages1.append(makePage("p3", QStringLiteral("Page"), t0, QStringLiteral("Hello")));
    store.applyPageUpdates(pages1);
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p3")) == QStringLiteral("Hello"));

    QVariantList pages2;
    pages2.append(makePage("p3", QStringLiteral("Page"), t1, QStringLiteral("World")));
    store.applyPageUpdates(pages2);
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p3")) == QStringLiteral("World"));
}

TEST_CASE("DataStore: applyPageUpdates normalizes ISO updatedAt to canonical UTC", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QVariantList pages;
    pages.append(makePage("p_iso", QStringLiteral("Page"),
                          QStringLiteral("2026-01-11T00:00:00.123Z"),
                          QStringLiteral("Hello")));
    store.applyPageUpdates(pages);

    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_iso")) == QStringLiteral("Hello"));
    REQUIRE(updatedAtForPage(store, QStringLiteral("p_iso")) == QStringLiteral("2026-01-11 00:00:00.123"));
}

TEST_CASE("DataStore: applyPageUpdates allows equal updatedAt to overwrite", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const QString timestamp = QStringLiteral("2026-01-11 00:00:00");

    QVariantMap first = makePage("p4", QStringLiteral("H"));
    first.insert("updatedAt", timestamp);
    QVariantList pages1;
    pages1.append(first);
    store.applyPageUpdates(pages1);
    REQUIRE(titleForPage(store, "p4") == QStringLiteral("H"));

    QVariantMap second = makePage("p4", QStringLiteral("He"));
    second.insert("updatedAt", timestamp);
    QVariantList pages2;
    pages2.append(second);
    store.applyPageUpdates(pages2);
    REQUIRE(titleForPage(store, "p4") == QStringLiteral("He"));
}

TEST_CASE("DataStore: resetDatabase preserves paired device metadata", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    store.savePairedDevice(QStringLiteral("device-1"),
                           QStringLiteral("Tablet"),
                           QStringLiteral("Workspace1"));
    store.setPairedDevicePreferredEndpoint(QStringLiteral("device-1"),
                                           QStringLiteral("192.168.1.10"),
                                           47888);

    REQUIRE(store.resetDatabase());

    const auto devices = store.getPairedDevices();
    const auto device = pairedDeviceById(devices, QStringLiteral("device-1"));
    REQUIRE(!device.isEmpty());
    REQUIRE(device.value(QStringLiteral("deviceId")).toString() == QStringLiteral("device-1"));
    REQUIRE(device.value(QStringLiteral("deviceName")).toString() == QStringLiteral("Tablet"));
    REQUIRE(device.value(QStringLiteral("workspaceName")).toString() == QStringLiteral("Workspace1"));
    REQUIRE(device.value(QStringLiteral("host")).toString() == QStringLiteral("192.168.1.10"));
    REQUIRE(device.value(QStringLiteral("port")).toInt() == 47888);
}

TEST_CASE("DataStore: unpaired device blocklist persists and is cleared by re-pairing", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    clearUnpairedDevices(store);

    QSignalSpy unpairedSpy(&store, &zinc::ui::DataStore::unpairedDevicesChanged);
    REQUIRE(unpairedSpy.isValid());

    REQUIRE_FALSE(store.isDeviceUnpaired(QStringLiteral("device-x")));

    store.addUnpairedDevice(QStringLiteral("device-x"),
                            QStringLiteral("Old Tablet"),
                            QStringLiteral("192.168.1.20"));
    REQUIRE(store.isDeviceUnpaired(QStringLiteral("device-x")));
    REQUIRE(unpairedSpy.count() == 1);

    const auto unpaired = store.getUnpairedDevices();
    REQUIRE(unpaired.size() == 1);
    const auto entry = unpaired.constFirst().toMap();
    REQUIRE(entry.value(QStringLiteral("deviceId")).toString() == QStringLiteral("device-x"));
    REQUIRE(entry.value(QStringLiteral("deviceName")).toString() == QStringLiteral("Old Tablet"));
    REQUIRE(entry.value(QStringLiteral("lastHost")).toString() == QStringLiteral("192.168.1.20"));

    // Explicit re-pairing clears the block so devices can be paired again on purpose.
    store.savePairedDevice(QStringLiteral("device-x"),
                           QStringLiteral("Old Tablet"),
                           QStringLiteral("Workspace1"));
    REQUIRE_FALSE(store.isDeviceUnpaired(QStringLiteral("device-x")));
    REQUIRE(unpairedSpy.count() == 2);
}

TEST_CASE("DataStore: removeUnpairedDevice unblocks a device", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    clearUnpairedDevices(store);

    store.addUnpairedDevice(QStringLiteral("device-y"), QStringLiteral("Phone"), QString());
    REQUIRE(store.isDeviceUnpaired(QStringLiteral("device-y")));

    store.removeUnpairedDevice(QStringLiteral("device-y"));
    REQUIRE_FALSE(store.isDeviceUnpaired(QStringLiteral("device-y")));
    REQUIRE(store.getUnpairedDevices().isEmpty());
}

TEST_CASE("DataStore: resetDatabase preserves unpaired device blocklist", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    store.addUnpairedDevice(QStringLiteral("device-z"), QStringLiteral("Laptop"), QStringLiteral("10.0.0.5"));
    REQUIRE(store.resetDatabase());

    REQUIRE(store.isDeviceUnpaired(QStringLiteral("device-z")));
    clearUnpairedDevices(store);
}

TEST_CASE("DataStore: applyPageUpdates allows equal updatedAt to overwrite contentMarkdown", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const QString timestamp = QStringLiteral("2026-01-11 00:00:00");

    QVariantList pages1;
    pages1.append(makePage("p5", QStringLiteral("Page"), timestamp, QStringLiteral("Hello")));
    store.applyPageUpdates(pages1);
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p5")) == QStringLiteral("Hello"));

    QVariantList pages2;
    pages2.append(makePage("p5", QStringLiteral("Page"), timestamp, QStringLiteral("World")));
    store.applyPageUpdates(pages2);
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p5")) == QStringLiteral("World"));
}

namespace {

QVariantMap makePageWithExplicitContent(const QString& pageId, const QString& updatedAt, const QString& content) {
    QVariantMap page = makePage(pageId, QStringLiteral("Page"), updatedAt);
    page.insert("contentMarkdown", content);
    return page;
}

// Content left in a store that holds `local` and then receives `remote` under the same timestamp.
QString equalTimestampOutcome(const QString& local, const QString& remote) {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    const auto ts = QStringLiteral("2026-10-17 11:35:39.938");
    const auto pageId = QStringLiteral("p_tie");
    store.applyPageUpdates({makePageWithExplicitContent(pageId, ts, local)});
    REQUIRE(store.getPageContentMarkdown(pageId) == local);
    store.applyPageUpdates({makePageWithExplicitContent(pageId, ts, remote)});
    REQUIRE_FALSE(store.hasPageConflict(pageId));
    return store.getPageContentMarkdown(pageId);
}

} // namespace

TEST_CASE("DataStore: equal updatedAt never replaces content with an empty body", "[qml][datastore][sync]") {
    REQUIRE(equalTimestampOutcome(QStringLiteral("# Daily\n\nNotes"), QString()) == QStringLiteral("# Daily\n\nNotes"));
}

TEST_CASE("DataStore: equal updatedAt fills an empty body from the remote", "[qml][datastore][sync]") {
    REQUIRE(equalTimestampOutcome(QString(), QStringLiteral("# Daily\n\nNotes")) == QStringLiteral("# Daily\n\nNotes"));
}

TEST_CASE("DataStore: equal updatedAt divergence converges to the same body on both peers", "[qml][datastore][sync]") {
    const auto a = QStringLiteral("Alpha edit");
    const auto b = QStringLiteral("Beta edit");
    // Each peer receives the other's version; both must keep the same one instead of swapping.
    REQUIRE(equalTimestampOutcome(a, b) == equalTimestampOutcome(b, a));
}

TEST_CASE("DataStore: equal updatedAt divergence resolves by tie-break without conflict", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto baseTs = QStringLiteral("2026-01-11 00:00:00.000");
    const auto sharedTs = QStringLiteral("2026-01-11 00:00:01.000");

    QVariantList base;
    base.append(makePage(QStringLiteral("p_equal_conflict"),
                         QStringLiteral("Page"),
                         baseTs,
                         QStringLiteral("Base")));
    store.applyPageUpdates(base);

    QVariantList local;
    local.append(makePage(QStringLiteral("p_equal_conflict"),
                          QStringLiteral("Page"),
                          sharedTs,
                          QStringLiteral("Local edit")));
    store.applyPageUpdates(local);

    QVariantList remote;
    remote.append(makePage(QStringLiteral("p_equal_conflict"),
                           QStringLiteral("Page"),
                           sharedTs,
                           QStringLiteral("Remote edit")));
    store.applyPageUpdates(remote);

    REQUIRE_FALSE(store.hasPageConflict(QStringLiteral("p_equal_conflict")));
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_equal_conflict")) == QStringLiteral("Remote edit"));
}

TEST_CASE("DataStore: applyPageUpdates applies sequential content patches in one batch", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QVariantList base;
    base.append(makePage(QStringLiteral("p_patch_batch"),
                         QStringLiteral("Page"),
                         QStringLiteral("2026-01-11 00:00:00.000"),
                         QStringLiteral("A\n")));
    store.applyPageUpdates(base);

    zinc::ui::TextDiff diff;
    const auto patch1 = diff.computeContentPatch(QStringLiteral("A\n"), QStringLiteral("A\nB\n"));
    const auto patch2 = diff.computeContentPatch(QStringLiteral("A\nB\n"), QStringLiteral("A\nB\nC\n"));
    REQUIRE_FALSE(patch1.isEmpty());
    REQUIRE_FALSE(patch2.isEmpty());

    QVariantMap update1 = makePage(QStringLiteral("p_patch_batch"),
                                   QStringLiteral("Page"),
                                   QStringLiteral("2026-01-11 00:00:01.000"));
    update1.insert(QStringLiteral("contentPatch"), patch1);

    QVariantMap update2 = makePage(QStringLiteral("p_patch_batch"),
                                   QStringLiteral("Page"),
                                   QStringLiteral("2026-01-11 00:00:02.000"));
    update2.insert(QStringLiteral("contentPatch"), patch2);

    QSignalSpy spy(&store, &zinc::ui::DataStore::pageContentChanged);
    REQUIRE(spy.isValid());

    QVariantList updates;
    updates.append(update1);
    updates.append(update2);
    store.applyPageUpdates(updates);

    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_patch_batch")) == QStringLiteral("A\nB\nC\n"));
    REQUIRE(spy.count() == 1);
}

TEST_CASE("DataStore: applyPageUpdates does not duplicate content when the same patch arrives twice", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    store.applyPageUpdates({makePage(QStringLiteral("p_patch_dup"),
                                     QStringLiteral("Page"),
                                     QStringLiteral("2026-01-11 00:00:00.000"),
                                     QStringLiteral("A\n"))});

    zinc::ui::TextDiff diff;
    const auto patch = diff.computeContentPatch(QStringLiteral("A\n"), QStringLiteral("A\nB\n"));
    REQUIRE_FALSE(patch.isEmpty());

    QVariantMap update = makePage(QStringLiteral("p_patch_dup"),
                                  QStringLiteral("Page"),
                                  QStringLiteral("2026-01-11 00:00:01.000"));
    update.insert(QStringLiteral("contentPatch"), patch);
    update.insert(QStringLiteral("baseHash"), contentMarkdownHash(QStringLiteral("A\n")));
    update.insert(QStringLiteral("resultHash"), contentMarkdownHash(QStringLiteral("A\nB\n")));

    store.applyPageUpdates({update});
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_patch_dup")) == QStringLiteral("A\nB\n"));

    // Duplicate delivery of the same patch (resend, full+stale-patch race, etc.)
    // must not re-insert the same lines.
    store.applyPageUpdates({update});
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_patch_dup")) == QStringLiteral("A\nB\n"));
    REQUIRE_FALSE(store.hasPageConflict(QStringLiteral("p_patch_dup")));
}

TEST_CASE("DataStore: applyPageUpdates does not duplicate a legacy patch with only a base timestamp", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto baseTimestamp = QStringLiteral("2026-01-11 00:00:00.000");
    store.applyPageUpdates({makePage(QStringLiteral("p_legacy_patch_dup"),
                                     QStringLiteral("Page"),
                                     baseTimestamp,
                                     QStringLiteral("A\n"))});

    zinc::ui::TextDiff diff;
    const auto patch = diff.computeContentPatch(QStringLiteral("A\n"), QStringLiteral("A\nB\n"));
    REQUIRE_FALSE(patch.isEmpty());

    QVariantMap update = makePage(QStringLiteral("p_legacy_patch_dup"),
                                  QStringLiteral("Page"),
                                  QStringLiteral("2026-01-11 00:00:01.000"));
    update.insert(QStringLiteral("contentPatch"), patch);
    update.insert(QStringLiteral("baseUpdatedAt"), baseTimestamp);

    store.applyPageUpdates({update});
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_legacy_patch_dup")) == QStringLiteral("A\nB\n"));

    store.applyPageUpdates({update});
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_legacy_patch_dup")) == QStringLiteral("A\nB\n"));
    REQUIRE_FALSE(store.hasPageConflict(QStringLiteral("p_legacy_patch_dup")));
}

TEST_CASE("DataStore: applyPageUpdates does not duplicate content for full update followed by stale patch in one batch", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    store.applyPageUpdates({makePage(QStringLiteral("p_full_stale"),
                                     QStringLiteral("Page"),
                                     QStringLiteral("2026-01-11 00:00:00.000"),
                                     QStringLiteral("A\n"))});

    zinc::ui::TextDiff diff;
    const auto stalePatch = diff.computeContentPatch(QStringLiteral("A\n"), QStringLiteral("A\nB\n"));
    REQUIRE_FALSE(stalePatch.isEmpty());

    QVariantMap fullUpdate = makePage(QStringLiteral("p_full_stale"),
                                      QStringLiteral("Page"),
                                      QStringLiteral("2026-01-11 00:00:01.000"),
                                      QStringLiteral("A\nB\n"));

    QVariantMap patchUpdate = makePage(QStringLiteral("p_full_stale"),
                                       QStringLiteral("Page"),
                                       QStringLiteral("2026-01-11 00:00:02.000"));
    patchUpdate.insert(QStringLiteral("contentPatch"), stalePatch);
    patchUpdate.insert(QStringLiteral("baseHash"), contentMarkdownHash(QStringLiteral("A\n")));
    patchUpdate.insert(QStringLiteral("resultHash"), contentMarkdownHash(QStringLiteral("A\nB\n")));

    store.applyPageUpdates({fullUpdate, patchUpdate});
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_full_stale")) == QStringLiteral("A\nB\n"));
}

TEST_CASE("DataStore: applyPageUpdates rejects a content patch whose base diverged", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    store.applyPageUpdates({makePage(QStringLiteral("p_patch_diverged"),
                                     QStringLiteral("Page"),
                                     QStringLiteral("2026-01-11 00:00:00.000"),
                                     QStringLiteral("X\n"))});

    zinc::ui::TextDiff diff;
    const auto patch = diff.computeContentPatch(QStringLiteral("A\n"), QStringLiteral("A\nB\n"));
    REQUIRE_FALSE(patch.isEmpty());

    QVariantMap update = makePage(QStringLiteral("p_patch_diverged"),
                                  QStringLiteral("Page"),
                                  QStringLiteral("2026-01-11 00:00:01.000"));
    update.insert(QStringLiteral("contentPatch"), patch);
    update.insert(QStringLiteral("baseHash"), contentMarkdownHash(QStringLiteral("A\n")));
    update.insert(QStringLiteral("resultHash"), contentMarkdownHash(QStringLiteral("A\nB\n")));

    QSignalSpy rejectedSpy(&store, &zinc::ui::DataStore::pageContentPatchRejected);
    REQUIRE(rejectedSpy.isValid());

    store.applyPageUpdates({update});

    // Local content must remain untouched; the patch was built against a different base.
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_patch_diverged")) == QStringLiteral("X\n"));
    REQUIRE(rejectedSpy.count() == 1);
    const auto rejectedIds = rejectedSpy.takeFirst().at(0).toStringList();
    REQUIRE(rejectedIds == QStringList{QStringLiteral("p_patch_diverged")});
}

TEST_CASE("DataStore: getPendingPagesForSync includes base and result hashes for patch rows", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const QString baseMarkdown =
        QStringLiteral("line1\nline2\nline3\nline4\nline5\nline6\nline7\nline8\nline9\nline10");
    store.applyPageUpdates({makePage(QStringLiteral("p_pending_hash"),
                                     QStringLiteral("Pending"),
                                     QStringLiteral("2026-01-01 00:00:01.000"),
                                     baseMarkdown)});

    const QString latest =
        QStringLiteral("line1\nline2\nline3\nline4\nline5 changed\nline6\nline7\nline8\nline9\nline10");
    store.savePageContentMarkdown(QStringLiteral("p_pending_hash"), latest);

    const auto pending = store.getPendingPagesForSync();
    REQUIRE(pending.size() == 1);
    const auto page = pending.constFirst().toMap();
    REQUIRE(page.contains(QStringLiteral("contentPatch")));
    REQUIRE(page.value(QStringLiteral("baseHash")).toString() == contentMarkdownHash(baseMarkdown));
    REQUIRE(page.value(QStringLiteral("resultHash")).toString() == contentMarkdownHash(latest));
}

TEST_CASE("DataStore: savePageContentMarkdown is a no-op when content unchanged", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto t0 = QStringLiteral("2026-01-11 00:00:00.000");
    QVariantList pages;
    pages.append(makePage("p_noop", QStringLiteral("Page"), t0, QStringLiteral("Hello")));
    store.applyPageUpdates(pages);

    QSignalSpy spy(&store, &zinc::ui::DataStore::pageContentChanged);
    REQUIRE(spy.isValid());

    const auto before = updatedAtForPage(store, QStringLiteral("p_noop"));
    REQUIRE(before == t0);

    store.savePageContentMarkdown(QStringLiteral("p_noop"), QStringLiteral("Hello"));

    REQUIRE(spy.count() == 0);
    const auto after = updatedAtForPage(store, QStringLiteral("p_noop"));
    REQUIRE(after == before);
}

TEST_CASE("DataStore: local content saves compact into one pending page sync row", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const QString baseMarkdown =
        QStringLiteral("line1\nline2\nline3\nline4\nline5\nline6\nline7\nline8\nline9\nline10");
    store.applyPageUpdates({makePage(QStringLiteral("p_pending"),
                                     QStringLiteral("Pending"),
                                     QStringLiteral("2026-01-01 00:00:01.000"),
                                     baseMarkdown)});

    store.savePageContentMarkdown(
        QStringLiteral("p_pending"),
        QStringLiteral("line1\nline2\nline3\nline4\nline5 changed\nline6\nline7\nline8\nline9\nline10"));
    const QString latest =
        QStringLiteral("line1\nline2\nline3\nline4\nline5 changed again\nline6\nline7\nline8\nline9\nline10");
    store.savePageContentMarkdown(QStringLiteral("p_pending"), latest);

    const auto pending = store.getPendingPagesForSync();
    REQUIRE(pending.size() == 1);
    const auto page = pending.constFirst().toMap();
    REQUIRE(page.value(QStringLiteral("pageId")).toString() == QStringLiteral("p_pending"));
    REQUIRE(page.contains(QStringLiteral("contentPatch")));
    REQUIRE_FALSE(page.contains(QStringLiteral("contentMarkdown")));
    REQUIRE(page.value(QStringLiteral("baseUpdatedAt")).toString() == QStringLiteral("2026-01-01 00:00:01.000"));
    REQUIRE(zinc::ui::TextDiff::applyContentPatchStatic(
                baseMarkdown,
                page.value(QStringLiteral("contentPatch")).toString()) == latest);
}

TEST_CASE("DataStore: markPendingPagesSynced keeps newer edits", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    store.applyPageUpdates({makePage(QStringLiteral("p_mark"),
                                     QStringLiteral("Mark"),
                                     QStringLiteral("2026-01-01 00:00:01.000"),
                                     QStringLiteral("Base"))});
    store.savePageContentMarkdown(QStringLiteral("p_mark"), QStringLiteral("First"));
    const auto firstPending = store.getPendingPagesForSync();
    REQUIRE(firstPending.size() == 1);
    const auto firstSent = firstPending.constFirst().toMap();

    store.savePageContentMarkdown(QStringLiteral("p_mark"), QStringLiteral("Second"));
    store.markPendingPagesSynced({firstSent});

    auto pending = store.getPendingPagesForSync();
    REQUIRE(pending.size() == 1);
    REQUIRE(pending.constFirst().toMap().value(QStringLiteral("updatedAt")).toString() !=
            firstSent.value(QStringLiteral("updatedAt")).toString());

    store.markPendingPagesSynced(pending);
    REQUIRE(store.getPendingPagesForSync().isEmpty());
}

TEST_CASE("DataStore: metadata-only rename creates pending page without content fields", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    store.applyPageUpdates({makePage(QStringLiteral("p_meta"),
                                     QStringLiteral("Old title"),
                                     QStringLiteral("2026-01-01 00:00:01.000"),
                                     QStringLiteral("Body"))});
    store.renamePage(QStringLiteral("p_meta"), QStringLiteral("New title"));

    const auto pending = store.getPendingPagesForSync();
    REQUIRE(pending.size() == 1);
    const auto page = pending.constFirst().toMap();
    REQUIRE(page.value(QStringLiteral("title")).toString() == QStringLiteral("New title"));
    REQUIRE_FALSE(page.contains(QStringLiteral("contentMarkdown")));
    REQUIRE_FALSE(page.contains(QStringLiteral("contentPatch")));
}

TEST_CASE("DataStore: incoming apply clears pending only when accepted", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    store.applyPageUpdates({makePage(QStringLiteral("p_incoming"),
                                     QStringLiteral("Incoming"),
                                     QStringLiteral("2026-01-01 00:00:01.000"),
                                     QStringLiteral("Base"))});
    store.savePageContentMarkdown(QStringLiteral("p_incoming"), QStringLiteral("Local"));
    REQUIRE(store.getPendingPagesForSync().size() == 1);

    store.applyPageUpdates({makePage(QStringLiteral("p_incoming"),
                                     QStringLiteral("Incoming"),
                                     QStringLiteral("2026-01-01 00:00:00.500"),
                                     QStringLiteral("Older remote"))});
    REQUIRE(store.getPendingPagesForSync().size() == 1);

    store.applyPageUpdates({makePage(QStringLiteral("p_incoming"),
                                     QStringLiteral("Incoming"),
                                     QStringLiteral("2027-01-01 00:00:03.000"),
                                     QStringLiteral("Local"))});
    REQUIRE(store.getPendingPagesForSync().isEmpty());
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_incoming")) == QStringLiteral("Local"));
}

TEST_CASE("DataStore: applyPageUpdates records a conflict when both sides changed since last sync", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto baseTs = QStringLiteral("2026-01-11 00:00:00.000");
    QVariantList base;
    base.append(makePage("p_conflict", QStringLiteral("Page"), baseTs, QStringLiteral("Base")));
    store.applyPageUpdates(base);

    store.savePageContentMarkdown(QStringLiteral("p_conflict"), QStringLiteral("Local edit"));
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_conflict")) == QStringLiteral("Local edit"));

    const auto localUpdated = updatedAtForPage(store, QStringLiteral("p_conflict"));
    REQUIRE_FALSE(localUpdated.isEmpty());
    auto localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss.zzz");
    if (!localTime.isValid()) {
        localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss");
    }
    REQUIRE(localTime.isValid());
    const auto remoteUpdated = localTime.addSecs(10).toString("yyyy-MM-dd HH:mm:ss.zzz");

    QVariantList incoming;
    incoming.append(makePage("p_conflict", QStringLiteral("Page"), remoteUpdated, QStringLiteral("Remote edit")));
    store.applyPageUpdates(incoming);

    REQUIRE(store.hasPageConflict(QStringLiteral("p_conflict")));
    // Local content is preserved until resolution.
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_conflict")) == QStringLiteral("Local edit"));

    store.resolvePageConflict(QStringLiteral("p_conflict"), QStringLiteral("remote"));
    REQUIRE_FALSE(store.hasPageConflict(QStringLiteral("p_conflict")));
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_conflict")) == QStringLiteral("Remote edit"));
}

TEST_CASE("DataStore: a patch built on the current local content is not a conflict", "[qml][datastore][sync]") {
    // Live co-editing: our edits went out but the sync base only advances on receive, so the
    // peer's next patch (built on top of our edits) looks like "both changed since base".
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto pageId = QStringLiteral("p_patch_on_local");
    store.applyPageUpdates({makePage(pageId,
                                     QStringLiteral("Page"),
                                     QStringLiteral("2026-01-11 00:00:00.000"),
                                     QStringLiteral("A\nB\n"))});

    const auto localMd = QStringLiteral("A local\nB\n");
    store.savePageContentMarkdown(pageId, localMd);
    const auto localTime = QDateTime::fromString(updatedAtForPage(store, pageId), "yyyy-MM-dd HH:mm:ss.zzz");
    REQUIRE(localTime.isValid());

    // Same line the local edit touched, so a three-way merge against the stale base would conflict.
    const auto remoteMd = QStringLiteral("A local!\nB remote\n");
    zinc::ui::TextDiff diff;
    const auto patch = diff.computeContentPatch(localMd, remoteMd);
    REQUIRE_FALSE(patch.isEmpty());

    QVariantMap update = makePage(pageId,
                                  QStringLiteral("Page"),
                                  localTime.addSecs(10).toString("yyyy-MM-dd HH:mm:ss.zzz"));
    update.insert(QStringLiteral("contentPatch"), patch);
    update.insert(QStringLiteral("baseHash"), contentMarkdownHash(localMd));
    update.insert(QStringLiteral("resultHash"), contentMarkdownHash(remoteMd));

    QSignalSpy conflictSpy(&store, &zinc::ui::DataStore::pageConflictDetected);
    REQUIRE(conflictSpy.isValid());

    store.applyPageUpdates({update});

    REQUIRE_FALSE(store.hasPageConflict(pageId));
    REQUIRE(conflictSpy.count() == 0);
    REQUIRE(store.getPageContentMarkdown(pageId) == remoteMd);
}

TEST_CASE("DataStore: a full update that already contains local edits is not a conflict", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto pageId = QStringLiteral("p_full_contains_local");
    store.applyPageUpdates({makePage(pageId,
                                     QStringLiteral("Page"),
                                     QStringLiteral("2026-01-11 00:00:00.000"),
                                     QStringLiteral("A\nB\nC\n"))});

    store.savePageContentMarkdown(pageId, QStringLiteral("A local\nB\nC\n"));
    const auto localTime = QDateTime::fromString(updatedAtForPage(store, pageId), "yyyy-MM-dd HH:mm:ss.zzz");
    REQUIRE(localTime.isValid());

    const auto remoteMd = QStringLiteral("A local\nB\nC remote\n");
    store.applyPageUpdates({makePage(pageId,
                                     QStringLiteral("Page"),
                                     localTime.addSecs(10).toString("yyyy-MM-dd HH:mm:ss.zzz"),
                                     remoteMd)});

    REQUIRE_FALSE(store.hasPageConflict(pageId));
    REQUIRE(store.getPageContentMarkdown(pageId) == remoteMd);
}

namespace {

// Pages long enough that a one-line edit is sent as a patch rather than full content.
QString linesDoc(const QString& first, const QString& last) {
    QStringList lines{first};
    for (int i = 0; i < 20; ++i) lines.append(QStringLiteral("Unchanged paragraph line %1").arg(i));
    lines.append(last);
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

} // namespace

TEST_CASE("DataStore: concurrent edits on different lines merge without a conflict", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto pageId = QStringLiteral("p_auto_merge");
    store.applyPageUpdates({makePage(pageId,
                                     QStringLiteral("Page"),
                                     QStringLiteral("2026-01-11 00:00:00.000"),
                                     linesDoc(QStringLiteral("A"), QStringLiteral("C")))});

    store.savePageContentMarkdown(pageId, linesDoc(QStringLiteral("A local"), QStringLiteral("C")));
    const auto localTime = QDateTime::fromString(updatedAtForPage(store, pageId), "yyyy-MM-dd HH:mm:ss.zzz");
    REQUIRE(localTime.isValid());

    const auto remoteUpdated = localTime.addSecs(10).toString("yyyy-MM-dd HH:mm:ss.zzz");
    const auto remoteMd = linesDoc(QStringLiteral("A"), QStringLiteral("C remote"));
    const auto mergedMd = linesDoc(QStringLiteral("A local"), QStringLiteral("C remote"));

    QSignalSpy conflictSpy(&store, &zinc::ui::DataStore::pageConflictDetected);
    QSignalSpy mergedSpy(&store, &zinc::ui::DataStore::pagesAutoMerged);
    REQUIRE(conflictSpy.isValid());
    REQUIRE(mergedSpy.isValid());

    store.applyPageUpdates({makePage(pageId, QStringLiteral("Page"), remoteUpdated, remoteMd)});

    REQUIRE_FALSE(store.hasPageConflict(pageId));
    REQUIRE(conflictSpy.count() == 0);
    REQUIRE(store.getPageContentMarkdown(pageId) == mergedMd);
    // Newer than both sides so peers adopt the merge instead of skipping it as stale.
    REQUIRE(updatedAtForPage(store, pageId) > remoteUpdated);
    REQUIRE(mergedSpy.count() == 1);
    REQUIRE(mergedSpy.takeFirst().at(0).toStringList() == QStringList{pageId});

    // The merge goes out as a patch on top of the remote version the peer holds.
    QVariantMap pending;
    for (const auto& entry : store.getPendingPagesForSync()) {
        if (entry.toMap().value(QStringLiteral("pageId")).toString() == pageId) pending = entry.toMap();
    }
    REQUIRE_FALSE(pending.isEmpty());
    REQUIRE(pending.value(QStringLiteral("baseHash")).toString() == contentMarkdownHash(remoteMd));
    REQUIRE(pending.value(QStringLiteral("resultHash")).toString() == contentMarkdownHash(mergedMd));
}

TEST_CASE("DataStore: an auto-merged update applies on the peer without a conflict", "[qml][datastore][sync]") {
    zinc::ui::DataStore local;
    REQUIRE(local.initialize());
    REQUIRE(local.resetDatabase());

    const auto pageId = QStringLiteral("p_auto_merge_echo");
    const auto baseMd = linesDoc(QStringLiteral("A"), QStringLiteral("C"));
    local.applyPageUpdates({makePage(pageId,
                                     QStringLiteral("Page"),
                                     QStringLiteral("2026-01-11 00:00:00.000"),
                                     baseMd)});
    local.savePageContentMarkdown(pageId, linesDoc(QStringLiteral("A local"), QStringLiteral("C")));
    const auto localTime = QDateTime::fromString(updatedAtForPage(local, pageId), "yyyy-MM-dd HH:mm:ss.zzz");
    const auto remoteMd = linesDoc(QStringLiteral("A"), QStringLiteral("C remote"));
    local.applyPageUpdates({makePage(pageId,
                                     QStringLiteral("Page"),
                                     localTime.addSecs(10).toString("yyyy-MM-dd HH:mm:ss.zzz"),
                                     remoteMd)});

    QVariantMap pending;
    for (const auto& entry : local.getPendingPagesForSync()) {
        if (entry.toMap().value(QStringLiteral("pageId")).toString() == pageId) pending = entry.toMap();
    }
    REQUIRE(pending.contains(QStringLiteral("contentPatch")));

    // Peer view: it holds remoteMd from its own edit and has never synced our local edit.
    local.resetDatabase();
    local.applyPageUpdates({makePage(pageId,
                                     QStringLiteral("Page"),
                                     QStringLiteral("2026-01-11 00:00:00.000"),
                                     baseMd)});
    local.savePageContentMarkdown(pageId, remoteMd);
    local.applyPageUpdates({pending});

    REQUIRE_FALSE(local.hasPageConflict(pageId));
    REQUIRE(local.getPageContentMarkdown(pageId) == linesDoc(QStringLiteral("A local"), QStringLiteral("C remote")));
}

TEST_CASE("DataStore: auto-merge keeps a one-sided title change", "[qml][datastore][sync][title]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto pageId = QStringLiteral("p_auto_merge_title");
    store.applyPageUpdates({makePage(pageId,
                                     QStringLiteral("Page"),
                                     QStringLiteral("2026-01-11 00:00:00.000"),
                                     QStringLiteral("A\nB\nC\n"))});
    store.savePageContentMarkdown(pageId, QStringLiteral("A local\nB\nC\n"));
    const auto localTime = QDateTime::fromString(updatedAtForPage(store, pageId), "yyyy-MM-dd HH:mm:ss.zzz");

    store.applyPageUpdates({makePage(pageId,
                                     QStringLiteral("Renamed"),
                                     localTime.addSecs(10).toString("yyyy-MM-dd HH:mm:ss.zzz"),
                                     QStringLiteral("A\nB\nC remote\n"))});

    REQUIRE_FALSE(store.hasPageConflict(pageId));
    REQUIRE(titleForPage(store, pageId) == QStringLiteral("Renamed"));
    REQUIRE(store.getPageContentMarkdown(pageId) == QStringLiteral("A local\nB\nC remote\n"));
}

TEST_CASE("DataStore: conflict payload includes local and remote device names", "[qml][datastore]") {
    QSettings settings;
    const auto key = QStringLiteral("sync/device_name");
    const bool hadOriginal = settings.contains(key);
    const auto originalName = settings.value(key).toString();
    settings.setValue(key, QStringLiteral("Desk Mac"));

    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto baseTs = QStringLiteral("2026-01-11 00:00:00.000");
    QVariantList base;
    base.append(makePage("p_device_conflict",
                         QStringLiteral("Page"),
                         baseTs,
                         QStringLiteral("Base"),
                         QStringLiteral("Desk Mac"),
                         QStringLiteral("Desk Mac")));
    store.applyPageUpdates(base);

    store.savePageContentMarkdown(QStringLiteral("p_device_conflict"), QStringLiteral("Local edit"));
    const auto localUpdated = updatedAtForPage(store, QStringLiteral("p_device_conflict"));
    REQUIRE_FALSE(localUpdated.isEmpty());
    auto localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss.zzz");
    if (!localTime.isValid()) {
        localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss");
    }
    REQUIRE(localTime.isValid());

    const auto remoteUpdated = localTime.addSecs(10).toString("yyyy-MM-dd HH:mm:ss.zzz");
    QVariantList incoming;
    incoming.append(makePage("p_device_conflict",
                             QStringLiteral("Page"),
                             remoteUpdated,
                             QStringLiteral("Remote edit"),
                             QStringLiteral("Travel Phone"),
                             QStringLiteral("Travel Phone")));
    store.applyPageUpdates(incoming);

    const auto conflict = store.getPageConflict(QStringLiteral("p_device_conflict"));
    REQUIRE(!conflict.isEmpty());
    REQUIRE(conflict.value(QStringLiteral("localDeviceName")).toString() == QStringLiteral("Desk Mac"));
    REQUIRE(conflict.value(QStringLiteral("remoteDeviceName")).toString() == QStringLiteral("Travel Phone"));

    if (hadOriginal) settings.setValue(key, originalName);
    else settings.remove(key);
}

TEST_CASE("DataStore: conflict uses remoteDeviceName from sync snapshot metadata", "[qml][datastore]") {
    QSettings settings;
    const auto key = QStringLiteral("sync/device_name");
    const bool hadOriginal = settings.contains(key);
    const auto originalName = settings.value(key).toString();
    settings.setValue(key, QStringLiteral("Desk Mac"));

    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto baseTs = QStringLiteral("2026-01-11 00:00:00.000");
    QVariantList base;
    base.append(makePage("p_remote_name_conflict",
                         QStringLiteral("Page"),
                         baseTs,
                         QStringLiteral("Base")));
    store.applyPageUpdates(base);

    store.savePageContentMarkdown(QStringLiteral("p_remote_name_conflict"), QStringLiteral("Local edit"));
    const auto localUpdated = updatedAtForPage(store, QStringLiteral("p_remote_name_conflict"));
    REQUIRE_FALSE(localUpdated.isEmpty());
    auto localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss.zzz");
    if (!localTime.isValid()) {
        localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss");
    }
    REQUIRE(localTime.isValid());

    QVariantMap remotePage = makePage("p_remote_name_conflict",
                                      QStringLiteral("Page"),
                                      localTime.addSecs(10).toString("yyyy-MM-dd HH:mm:ss.zzz"),
                                      QStringLiteral("Remote edit"));
    remotePage.insert(QStringLiteral("remoteDeviceName"), QStringLiteral("Travel Phone"));
    QVariantList incoming;
    incoming.append(remotePage);
    store.applyPageUpdates(incoming);

    const auto conflict = store.getPageConflict(QStringLiteral("p_remote_name_conflict"));
    REQUIRE(!conflict.isEmpty());
    REQUIRE(conflict.value(QStringLiteral("localDeviceName")).toString() == QStringLiteral("Desk Mac"));
    REQUIRE(conflict.value(QStringLiteral("remoteDeviceName")).toString() == QStringLiteral("Travel Phone"));

    if (hadOriginal) settings.setValue(key, originalName);
    else settings.remove(key);
}

TEST_CASE("DataStore: resolvePageConflict merge applies merged markdown", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto baseTs = QStringLiteral("2026-01-11 00:00:00.000");
    QVariantList base;
    base.append(makePage("p_merge", QStringLiteral("Page"), baseTs, QStringLiteral("a\nb\nc")));
    store.applyPageUpdates(base);

    // Both sides renamed the page, so the clean content merge still needs the dialog.
    store.saveAllPages({makePage("p_merge", QStringLiteral("Local title"))});
    store.savePageContentMarkdown(QStringLiteral("p_merge"), QStringLiteral("a\nb\nc\nours"));
    const auto localUpdated = updatedAtForPage(store, QStringLiteral("p_merge"));
    auto localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss.zzz");
    if (!localTime.isValid()) {
        localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss");
    }
    REQUIRE(localTime.isValid());
    const auto remoteUpdated = localTime.addSecs(10).toString("yyyy-MM-dd HH:mm:ss.zzz");

    QVariantList incoming;
    incoming.append(makePage("p_merge", QStringLiteral("Remote title"), remoteUpdated, QStringLiteral("theirs\na\nb\nc")));
    store.applyPageUpdates(incoming);
    REQUIRE(store.hasPageConflict(QStringLiteral("p_merge")));

    store.resolvePageConflict(QStringLiteral("p_merge"), QStringLiteral("merge"));
    REQUIRE_FALSE(store.hasPageConflict(QStringLiteral("p_merge")));
    const auto merged = store.getPageContentMarkdown(QStringLiteral("p_merge"));
    REQUIRE(merged.contains(QStringLiteral("theirs")));
    REQUIRE(merged.contains(QStringLiteral("ours")));
    REQUIRE_FALSE(merged.contains(QStringLiteral("<<<<<<<")));
}

TEST_CASE("DataStore: resolvePageConflict merge refuses marker-producing conflicts", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto baseTs = QStringLiteral("2026-01-11 00:00:00.000");
    QVariantList base;
    base.append(makePage(QStringLiteral("p_marker_conflict"),
                         QStringLiteral("Page"),
                         baseTs,
                         QStringLiteral("same")));
    store.applyPageUpdates(base);

    store.savePageContentMarkdown(QStringLiteral("p_marker_conflict"), QStringLiteral("ours"));
    const auto localUpdated = updatedAtForPage(store, QStringLiteral("p_marker_conflict"));
    auto localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss.zzz");
    if (!localTime.isValid()) {
        localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss");
    }
    REQUIRE(localTime.isValid());
    const auto remoteUpdated = localTime.addSecs(10).toString("yyyy-MM-dd HH:mm:ss.zzz");

    QVariantList incoming;
    incoming.append(makePage(QStringLiteral("p_marker_conflict"),
                             QStringLiteral("Page"),
                             remoteUpdated,
                             QStringLiteral("theirs")));
    store.applyPageUpdates(incoming);
    REQUIRE(store.hasPageConflict(QStringLiteral("p_marker_conflict")));

    const auto preview = store.previewMergeForPageConflict(QStringLiteral("p_marker_conflict"));
    REQUIRE(preview.value(QStringLiteral("kind")).toString() == QStringLiteral("conflict"));

    store.resolvePageConflict(QStringLiteral("p_marker_conflict"), QStringLiteral("merge"));
    REQUIRE(store.hasPageConflict(QStringLiteral("p_marker_conflict")));
    const auto content = store.getPageContentMarkdown(QStringLiteral("p_marker_conflict"));
    REQUIRE(content == QStringLiteral("ours"));
    REQUIRE_FALSE(content.contains(QStringLiteral("<<<<<<<")));
    REQUIRE_FALSE(content.contains(QStringLiteral(">>>>>>>")));
}

TEST_CASE("DataStore: title-only divergence creates conflict and merge combines titles", "[qml][datastore][title]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto baseTs = QStringLiteral("2026-01-11 00:00:00.000");
    QVariantList base;
    base.append(makePage("p_title_conflict", QStringLiteral("Page"), baseTs, QStringLiteral("Body")));
    store.applyPageUpdates(base);

    QVariantList localEdit;
    localEdit.append(makePage("p_title_conflict", QStringLiteral("Local title"), QString(), QStringLiteral("Body")));
    store.saveAllPages(localEdit);
    const auto remoteUpdated = QStringLiteral("2099-01-01 00:00:00.000");

    QVariantList incoming;
    incoming.append(makePage("p_title_conflict", QStringLiteral("Remote title"), remoteUpdated, QStringLiteral("Body")));
    store.applyPageUpdates(incoming);
    REQUIRE(store.hasPageConflict(QStringLiteral("p_title_conflict")));

    const auto preview = store.previewMergeForPageConflict(QStringLiteral("p_title_conflict"));
    REQUIRE(preview.value(QStringLiteral("mergedTitle")).toString() == QStringLiteral("Local title | Remote title"));

    store.resolvePageConflict(QStringLiteral("p_title_conflict"), QStringLiteral("merge"));
    REQUIRE_FALSE(store.hasPageConflict(QStringLiteral("p_title_conflict")));
    REQUIRE(titleForPage(store, QStringLiteral("p_title_conflict")) == QStringLiteral("Local title | Remote title"));
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_title_conflict")) == QStringLiteral("Body"));
}

TEST_CASE("DataStore: multi-device title sync delta applies reliably with sync cursors", "[qml][datastore][sync][title]") {
    EnvVarGuard pathGuard("ZINC_DB_PATH");
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto authorPath = dir.filePath(QStringLiteral("author.db"));
    const auto peerPath = dir.filePath(QStringLiteral("peer.db"));

    QVariantList fullToPeer;
    QVariantList deltaToPeer;

    {
        qputenv("ZINC_DB_PATH", authorPath.toUtf8());
        zinc::ui::DataStore author;
        REQUIRE(author.initialize());
        REQUIRE(author.resetDatabase());

        // Author starts with one page and prepares full snapshot.
        QVariantList authorInitial;
        authorInitial.append(makePage("p_sync_title", QStringLiteral("Alpha"), QString(), QStringLiteral("Body")));
        author.saveAllPages(authorInitial);
        fullToPeer = author.getPagesForSync();
        REQUIRE(fullToPeer.size() == 1);

        const auto peerCursor = maxCursorFromPages(fullToPeer);
        REQUIRE_FALSE(peerCursor.updatedAt.isEmpty());
        REQUIRE_FALSE(peerCursor.pageId.isEmpty());

        // Author renames title and prepares delta snapshot from cursor.
        QVariantList authorRename;
        authorRename.append(makePage("p_sync_title",
                                     QStringLiteral("Alpha renamed"),
                                     QStringLiteral("2099-01-01 00:00:00.000"),
                                     QStringLiteral("Body")));
        author.applyPageUpdates(authorRename);
        deltaToPeer = author.getPagesForSyncSince(peerCursor.updatedAt, peerCursor.pageId);
        REQUIRE(deltaToPeer.size() >= 1);
    }

    {
        qputenv("ZINC_DB_PATH", peerPath.toUtf8());
        zinc::ui::DataStore peer;
        REQUIRE(peer.initialize());
        REQUIRE(peer.resetDatabase());

        peer.applyPageUpdates(fullToPeer);
        REQUIRE(titleForPage(peer, QStringLiteral("p_sync_title")) == QStringLiteral("Alpha"));

        peer.applyPageUpdates(deltaToPeer);
        REQUIRE(titleForPage(peer, QStringLiteral("p_sync_title")) == QStringLiteral("Alpha renamed"));
    }
}

TEST_CASE("DataStore: resolvePageConflict uses timestamp newer than both conflict sides", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto baseTs = QStringLiteral("2026-01-11 00:00:00.000");
    QVariantList base;
    base.append(makePage("p_monotonic", QStringLiteral("Page"), baseTs, QStringLiteral("Base")));
    store.applyPageUpdates(base);

    store.savePageContentMarkdown(QStringLiteral("p_monotonic"), QStringLiteral("Local edit"));
    const auto localUpdated = updatedAtForPage(store, QStringLiteral("p_monotonic"));
    auto localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss.zzz");
    if (!localTime.isValid()) {
        localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss");
    }
    REQUIRE(localTime.isValid());

    const auto remoteUpdated = localTime.addSecs(10).toString("yyyy-MM-dd HH:mm:ss.zzz");
    QVariantList incoming;
    incoming.append(makePage("p_monotonic", QStringLiteral("Page"), remoteUpdated, QStringLiteral("Remote edit")));
    store.applyPageUpdates(incoming);
    REQUIRE(store.hasPageConflict(QStringLiteral("p_monotonic")));

    store.resolvePageConflict(QStringLiteral("p_monotonic"), QStringLiteral("remote"));
    REQUIRE_FALSE(store.hasPageConflict(QStringLiteral("p_monotonic")));

    const auto resolvedUpdated = updatedAtForPage(store, QStringLiteral("p_monotonic"));
    auto resolvedTime = QDateTime::fromString(resolvedUpdated, "yyyy-MM-dd HH:mm:ss.zzz");
    if (!resolvedTime.isValid()) {
        resolvedTime = QDateTime::fromString(resolvedUpdated, "yyyy-MM-dd HH:mm:ss");
    }
    REQUIRE(resolvedTime.isValid());

    const auto remoteTime = QDateTime::fromString(remoteUpdated, "yyyy-MM-dd HH:mm:ss.zzz");
    REQUIRE(remoteTime.isValid());
    REQUIRE(resolvedTime > remoteTime);
}

TEST_CASE("DataStore: resolvePageConflict queues the resolved page for the peer", "[qml][datastore][sync]") {
    const auto resolution = GENERATE(QStringLiteral("local"), QStringLiteral("remote"));

    zinc::ui::DataStore local;
    REQUIRE(local.initialize());
    REQUIRE(local.resetDatabase());

    const auto pageId = QStringLiteral("p_resolve_push");
    const auto baseTs = QStringLiteral("2026-01-11 00:00:00.000");
    const auto baseMd = linesDoc(QStringLiteral("A"), QStringLiteral("C"));
    const auto localMd = linesDoc(QStringLiteral("A local"), QStringLiteral("C"));
    const auto remoteMd = linesDoc(QStringLiteral("A remote"), QStringLiteral("C"));
    local.applyPageUpdates({makePage(pageId, QStringLiteral("Page"), baseTs, baseMd)});
    local.savePageContentMarkdown(pageId, localMd);
    const auto localUpdated = updatedAtForPage(local, pageId);
    const auto localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss.zzz");
    REQUIRE(localTime.isValid());
    const auto remoteUpdated = localTime.addSecs(10).toString("yyyy-MM-dd HH:mm:ss.zzz");
    local.applyPageUpdates({makePage(pageId, QStringLiteral("Page"), remoteUpdated, remoteMd)});
    REQUIRE(local.hasPageConflict(pageId));

    QSignalSpy resolvedSpy(&local, &zinc::ui::DataStore::pageConflictResolved);
    REQUIRE(resolvedSpy.isValid());
    local.resolvePageConflict(pageId, resolution);
    REQUIRE(resolvedSpy.count() == 1);
    const auto resolvedMd = resolution == QStringLiteral("local") ? localMd : remoteMd;
    REQUIRE(local.getPageContentMarkdown(pageId) == resolvedMd);

    // Without a pending row, delta syncs never send the resolution and the peer keeps its version.
    QVariantMap pending;
    for (const auto& entry : local.getPendingPagesForSync()) {
        if (entry.toMap().value(QStringLiteral("pageId")).toString() == pageId) pending = entry.toMap();
    }
    REQUIRE_FALSE(pending.isEmpty());
    REQUIRE(pending.value(QStringLiteral("updatedAt")).toString() == updatedAtForPage(local, pageId));

    // Peer view: it holds remoteMd from its own edit and recorded the same conflict.
    zinc::ui::DataStore& peer = local;
    peer.resetDatabase();
    peer.applyPageUpdates({makePage(pageId, QStringLiteral("Page"), baseTs, baseMd)});
    peer.savePageContentMarkdown(pageId, remoteMd);
    const auto peerTime = QDateTime::fromString(updatedAtForPage(peer, pageId), "yyyy-MM-dd HH:mm:ss.zzz");
    REQUIRE(peerTime.isValid());
    peer.applyPageUpdates({makePage(pageId,
                                    QStringLiteral("Page"),
                                    peerTime.addSecs(1).toString("yyyy-MM-dd HH:mm:ss.zzz"),
                                    localMd)});
    REQUIRE(peer.hasPageConflict(pageId));

    peer.applyPageUpdates({pending});

    REQUIRE_FALSE(peer.hasPageConflict(pageId));
    REQUIRE(peer.getPageContentMarkdown(pageId) == resolvedMd);
}

TEST_CASE("DataStore: incoming resolved page clears existing conflict", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto baseTs = QStringLiteral("2026-01-11 00:00:00.000");
    QVariantList base;
    base.append(makePage("p_resolve", QStringLiteral("Page"), baseTs, QStringLiteral("Base")));
    store.applyPageUpdates(base);

    store.savePageContentMarkdown(QStringLiteral("p_resolve"), QStringLiteral("Local edit"));
    const auto localUpdated = updatedAtForPage(store, QStringLiteral("p_resolve"));
    REQUIRE_FALSE(localUpdated.isEmpty());

    auto localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss.zzz");
    if (!localTime.isValid()) {
        localTime = QDateTime::fromString(localUpdated, "yyyy-MM-dd HH:mm:ss");
    }
    REQUIRE(localTime.isValid());

    const auto remoteAtConflict = localTime.addSecs(10).toString("yyyy-MM-dd HH:mm:ss.zzz");
    QVariantList incomingConflict;
    incomingConflict.append(makePage("p_resolve", QStringLiteral("Page"), remoteAtConflict, QStringLiteral("Remote edit")));
    store.applyPageUpdates(incomingConflict);
    REQUIRE(store.hasPageConflict(QStringLiteral("p_resolve")));

    // Simulate a "no-op" local write (e.g., autosave) that bumps updated_at without changing content.
    store.savePageContentMarkdown(QStringLiteral("p_resolve"), QStringLiteral("Local edit"));

    // Simulate the other device resolving and sending a newer snapshot.
    const auto remoteResolved = localTime.addSecs(60).toString("yyyy-MM-dd HH:mm:ss.zzz");
    QVariantList incomingResolved;
    incomingResolved.append(makePage("p_resolve", QStringLiteral("Page"), remoteResolved, QStringLiteral("Remote chosen")));
    store.applyPageUpdates(incomingResolved);

    REQUIRE_FALSE(store.hasPageConflict(QStringLiteral("p_resolve")));
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_resolve")) == QStringLiteral("Remote chosen"));
}

TEST_CASE("DataStore: saveAllPages records deleted pages tombstones", "[qml][datastore]") {
    QSettings settings;
    settings.remove(QStringLiteral("sync/deleted_pages_retention"));

    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QVariantList initial;
    initial.append(makePage("del1", QStringLiteral("A")));
    initial.append(makePage("del2", QStringLiteral("B")));
    store.saveAllPages(initial);

    QVariantList after;
    after.append(makePage("del1", QStringLiteral("A")));
    store.saveAllPages(after);

    REQUIRE_FALSE(deletedPagePresent(store, "del1"));
    REQUIRE(deletedPagePresent(store, "del2"));
}

TEST_CASE("DataStore: applyDeletedPageUpdates removes pages", "[qml][datastore]") {
    QSettings settings;
    settings.remove(QStringLiteral("sync/deleted_pages_retention"));

    QVariantList deleted;
    QVariantList pages;
    pages.append(makePage("del3", QStringLiteral("Page")));

    {
        zinc::ui::DataStore author;
        REQUIRE(author.initialize());
        REQUIRE(author.resetDatabase());
        author.saveAllPages(pages);
        author.deletePage(QStringLiteral("del3"));
        REQUIRE(deletedPagePresent(author, "del3"));
        deleted = author.getDeletedPagesForSync();
    }

    zinc::ui::DataStore peer;
    REQUIRE(peer.initialize());
    REQUIRE(peer.resetDatabase());
    peer.saveAllPages(pages);
    REQUIRE(titleForPage(peer, "del3") == QStringLiteral("Page"));

    peer.applyDeletedPageUpdates(deleted);
    REQUIRE(titleForPage(peer, "del3").isEmpty());
    REQUIRE(deletedPagePresent(peer, "del3"));
}

TEST_CASE("DataStore: applyDeletedPageUpdates keeps newer local page edits", "[qml][datastore]") {
    QSettings settings;
    settings.remove(QStringLiteral("sync/deleted_pages_retention"));

    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QVariantList pages;
    pages.append(makePage("keep_local", QStringLiteral("Page"),
                          QStringLiteral("2026-01-11 00:00:10.000"),
                          QStringLiteral("Older body")));
    store.applyPageUpdates(pages);

    store.savePageContentMarkdown(QStringLiteral("keep_local"), QStringLiteral("Newer local body"));
    const auto localUpdatedAt = updatedAtForPage(store, QStringLiteral("keep_local"));
    REQUIRE_FALSE(localUpdatedAt.isEmpty());

    QVariantList deletedPages;
    QVariantMap deleted;
    deleted.insert(QStringLiteral("pageId"), QStringLiteral("keep_local"));
    deleted.insert(QStringLiteral("deletedAt"), QStringLiteral("2026-01-11 00:00:20.000"));
    deletedPages.append(deleted);

    REQUIRE(localUpdatedAt > QStringLiteral("2026-01-11 00:00:20.000"));

    store.applyDeletedPageUpdates(deletedPages);

    REQUIRE(titleForPage(store, QStringLiteral("keep_local")) == QStringLiteral("Page"));
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("keep_local")) == QStringLiteral("Newer local body"));
    REQUIRE_FALSE(deletedPagePresent(store, QStringLiteral("keep_local")));
}

TEST_CASE("DataStore: applyDeletedPageUpdates keeps subtree when descendant has newer local edit", "[qml][datastore]") {
    QSettings settings;
    settings.remove(QStringLiteral("sync/deleted_pages_retention"));

    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QVariantList pages;
    QVariantMap parent = makePage("parent_keep", QStringLiteral("Parent"),
                                  QStringLiteral("2026-01-11 00:00:10.000"),
                                  QStringLiteral("Parent body"));
    parent.insert(QStringLiteral("parentId"), QString());
    pages.append(parent);

    QVariantMap child = makePage("child_keep", QStringLiteral("Child"),
                                 QStringLiteral("2026-01-11 00:00:10.000"),
                                 QStringLiteral("Child body"));
    child.insert(QStringLiteral("parentId"), QStringLiteral("parent_keep"));
    child.insert(QStringLiteral("depth"), 1);
    pages.append(child);
    store.applyPageUpdates(pages);

    store.savePageContentMarkdown(QStringLiteral("child_keep"), QStringLiteral("Child newer local body"));

    QVariantList deletedPages;
    QVariantMap deleted;
    deleted.insert(QStringLiteral("pageId"), QStringLiteral("parent_keep"));
    deleted.insert(QStringLiteral("deletedAt"), QStringLiteral("2026-01-11 00:00:20.000"));
    deletedPages.append(deleted);

    store.applyDeletedPageUpdates(deletedPages);

    REQUIRE(titleForPage(store, QStringLiteral("parent_keep")) == QStringLiteral("Parent"));
    REQUIRE(titleForPage(store, QStringLiteral("child_keep")) == QStringLiteral("Child"));
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("child_keep")) == QStringLiteral("Child newer local body"));
    REQUIRE_FALSE(deletedPagePresent(store, QStringLiteral("parent_keep")));
    REQUIRE_FALSE(deletedPagePresent(store, QStringLiteral("child_keep")));
}

TEST_CASE("DataStore: migration populates contentMarkdown from legacy blocks", "[qml][datastore]") {
    EnvVarGuard pathGuard("ZINC_DB_PATH");
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto dbPath = dir.filePath(QStringLiteral("zinc_migration.db"));

    {
        const auto connectionName = QStringLiteral("zinc_migration_seed");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
            db.setDatabaseName(dbPath);
            REQUIRE(db.open());

            QSqlQuery q(db);
            REQUIRE(q.exec(QStringLiteral("PRAGMA user_version = 3")));
            REQUIRE(q.exec(QStringLiteral(
                "CREATE TABLE pages ("
                "id TEXT PRIMARY KEY,"
                "title TEXT NOT NULL DEFAULT 'Untitled',"
                "parent_id TEXT,"
                "depth INTEGER DEFAULT 0,"
                "sort_order INTEGER DEFAULT 0,"
                "created_at TEXT DEFAULT CURRENT_TIMESTAMP,"
                "updated_at TEXT DEFAULT CURRENT_TIMESTAMP"
                ")")));
            REQUIRE(q.exec(QStringLiteral(
                "CREATE TABLE blocks ("
                "id TEXT PRIMARY KEY,"
                "page_id TEXT NOT NULL,"
                "block_type TEXT NOT NULL DEFAULT 'paragraph',"
                "content TEXT DEFAULT '',"
                "depth INTEGER DEFAULT 0,"
                "checked INTEGER DEFAULT 0,"
                "collapsed INTEGER DEFAULT 0,"
                "language TEXT DEFAULT '',"
                "heading_level INTEGER DEFAULT 0,"
                "sort_order INTEGER DEFAULT 0,"
                "created_at TEXT DEFAULT CURRENT_TIMESTAMP,"
                "updated_at TEXT DEFAULT CURRENT_TIMESTAMP"
                ")")));

            QSqlQuery insertPage(db);
            insertPage.prepare(QStringLiteral(
                "INSERT INTO pages (id, title, parent_id, depth, sort_order, updated_at) VALUES (?, ?, ?, ?, ?, ?)"));
            insertPage.addBindValue(QStringLiteral("p_legacy"));
            insertPage.addBindValue(QStringLiteral("Legacy"));
            insertPage.addBindValue(QString());
            insertPage.addBindValue(0);
            insertPage.addBindValue(0);
            insertPage.addBindValue(QStringLiteral("2026-01-11 00:00:00"));
            REQUIRE(insertPage.exec());

            QSqlQuery insertBlock(db);
            insertBlock.prepare(QStringLiteral(
                "INSERT INTO blocks (id, page_id, block_type, content, depth, checked, collapsed, language, heading_level, sort_order, updated_at) "
                "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
            insertBlock.addBindValue(QStringLiteral("b1"));
            insertBlock.addBindValue(QStringLiteral("p_legacy"));
            insertBlock.addBindValue(QStringLiteral("paragraph"));
            insertBlock.addBindValue(QStringLiteral("Hello"));
            insertBlock.addBindValue(0);
            insertBlock.addBindValue(0);
            insertBlock.addBindValue(0);
            insertBlock.addBindValue(QString());
            insertBlock.addBindValue(0);
            insertBlock.addBindValue(0);
            insertBlock.addBindValue(QStringLiteral("2026-01-11 00:00:00"));
            REQUIRE(insertBlock.exec());

            db.close();
        }
        QSqlDatabase::removeDatabase(connectionName);
    }

    qputenv("ZINC_DB_PATH", dbPath.toUtf8());
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.schemaVersion() >= 4);

    REQUIRE(store.getPageContentMarkdown(QStringLiteral("p_legacy")) ==
            QStringLiteral("Hello\n"));
}

TEST_CASE("DataStore: deletion records are never pruned", "[qml][datastore]") {
    QSettings settings;
    settings.setValue(QStringLiteral("sync/deleted_pages_retention"), 2); // the removed limit is ignored
    const auto cleanup = qScopeGuard([] { QSettings().remove(QStringLiteral("sync/deleted_pages_retention")); });

    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QVariantList pages;
    pages.append(makePage("d1", QStringLiteral("P1")));
    pages.append(makePage("d2", QStringLiteral("P2")));
    pages.append(makePage("d3", QStringLiteral("P3")));
    store.saveAllPages(pages);

    store.deletePage(QStringLiteral("d1"));
    store.deletePage(QStringLiteral("d2"));
    store.deletePage(QStringLiteral("d3"));

    for (const auto* id : {"d1", "d2", "d3"}) {
        INFO(id);
        REQUIRE(deletedPagePresent(store, QString::fromLatin1(id)));
    }
}

TEST_CASE("DataStore: paired device endpoint round-trip", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto deviceId = QStringLiteral("endpoint-roundtrip-device");
    store.savePairedDevice(deviceId, "Device 1", "ws1");
    store.updatePairedDeviceEndpoint(deviceId, "192.168.1.2", 4242);

    const auto devices = store.getPairedDevices();
    const auto device = pairedDeviceById(devices, deviceId);
    REQUIRE(!device.isEmpty());
    REQUIRE(device.value("deviceId").toString() == deviceId);
    REQUIRE(device.value("host").toString() == QStringLiteral("192.168.1.2"));
    REQUIRE(device.value("port").toInt() == 4242);
}

TEST_CASE("DataStore: a paired device keeps its last seen legacy workspace name", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto deviceId = QStringLiteral("legacy-name-device");
    // The pairing UI saves without a name; SyncController fills it in.
    store.savePairedDevice(deviceId, "Phone");
    REQUIRE(pairedDeviceById(store.getPairedDevices(), deviceId).value("workspaceId").toString().isEmpty());

    QSignalSpy changed(&store, &zinc::ui::DataStore::pairedDevicesChanged);
    store.setPairedDeviceLegacyName(deviceId, " Phone Notes ");
    REQUIRE(changed.count() == 1);
    REQUIRE(pairedDeviceById(store.getPairedDevices(), deviceId).value("workspaceId").toString() == "Phone Notes");

    // Unchanged names, unknown devices and empty names write nothing.
    store.setPairedDeviceLegacyName(deviceId, "Phone Notes");
    store.setPairedDeviceLegacyName("unknown-device", "Other");
    store.setPairedDeviceLegacyName(deviceId, "  ");
    REQUIRE(changed.count() == 1);

    // Saving the pairing again without a name keeps the stored one.
    store.savePairedDevice(deviceId, "Renamed phone");
    const auto device = pairedDeviceById(store.getPairedDevices(), deviceId);
    REQUIRE(device.value("deviceName").toString() == "Renamed phone");
    REQUIRE(device.value("workspaceId").toString() == "Phone Notes");
    store.savePairedDevice(deviceId, "Renamed phone", "zinc-bbbb2222");
    REQUIRE(pairedDeviceById(store.getPairedDevices(), deviceId).value("workspaceId").toString() == "zinc-bbbb2222");
}

TEST_CASE("DataStore: preferred device endpoint is stable across updates", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto deviceId = QStringLiteral("preferred-endpoint-device");
    store.savePairedDevice(deviceId, "Device 1", "ws1");
    store.setPairedDevicePreferredEndpoint(deviceId, "do7", 47888);
    store.updatePairedDeviceEndpoint(deviceId, "192.168.1.12", 47888);

    const auto devices = store.getPairedDevices();
    const auto device = pairedDeviceById(devices, deviceId);
    REQUIRE(!device.isEmpty());
    REQUIRE(device.value("deviceId").toString() == deviceId);
    REQUIRE(device.value("host").toString() == QStringLiteral("do7"));
    REQUIRE(device.value("port").toInt() == 47888);
    REQUIRE(device.value("lastSeenHost").toString() == QStringLiteral("192.168.1.12"));
    REQUIRE(device.value("lastSeenPort").toInt() == 47888);
}

TEST_CASE("DataStore: multiple paired devices may share the same name", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    store.savePairedDevice("dev1", "Zinc Device", "ws1");
    store.savePairedDevice("dev2", "Zinc Device", "ws1");

    const auto devices = store.getPairedDevices();
    REQUIRE(!pairedDeviceById(devices, QStringLiteral("dev1")).isEmpty());
    REQUIRE(!pairedDeviceById(devices, QStringLiteral("dev2")).isEmpty());
}

TEST_CASE("DataStore: paired device name can be updated", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    store.savePairedDevice("dev1", "Old Name", "ws1");
    store.setPairedDeviceName("dev1", "Travel Phone");

    const auto devices = store.getPairedDevices();
    const auto device = pairedDeviceById(devices, QStringLiteral("dev1"));
    REQUIRE(!device.isEmpty());
    REQUIRE(device.value("deviceId").toString() == QStringLiteral("dev1"));
    REQUIRE(device.value("deviceName").toString() == QStringLiteral("Travel Phone"));
}

TEST_CASE("DataStore: page authorship tracks the displayed username", "[qml][datastore]") {
    SettingsKeyGuard userNameGuard(QStringLiteral("user/display_name"));
    SettingsKeyGuard aliasesGuard(QStringLiteral("user/display_name_aliases"));
    SettingsKeyGuard deviceNameGuard(QStringLiteral("sync/device_name"));
    QSettings settings;
    settings.remove(QStringLiteral("user/display_name"));
    settings.remove(QStringLiteral("user/display_name_aliases"));
    settings.setValue(QStringLiteral("sync/device_name"), QStringLiteral("Desk Mac"));

    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    store.setCurrentUserName(QStringLiteral("Raleigh"));

    const auto pageId = store.createPage(QStringLiteral("Daily"), QString(), QString(), 0, 0);
    REQUIRE_FALSE(pageId.isEmpty());

    auto page = store.getPage(pageId);
    REQUIRE(page.value("createdBy").toString() == QStringLiteral("Raleigh"));
    REQUIRE(page.value("lastUpdatedBy").toString() == QStringLiteral("Raleigh"));

    store.setCurrentUserName(QStringLiteral("Alex"));
    store.renamePage(pageId, QStringLiteral("Daily Notes"));

    page = store.getPage(pageId);
    REQUIRE(page.value("createdBy").toString() == QStringLiteral("Raleigh"));
    REQUIRE(page.value("lastUpdatedBy").toString() == QStringLiteral("Alex"));
}

TEST_CASE("DataStore: page list marks remote-authored pages as shared", "[qml][datastore]") {
    SettingsKeyGuard userNameGuard(QStringLiteral("user/display_name"));
    SettingsKeyGuard aliasesGuard(QStringLiteral("user/display_name_aliases"));
    QSettings settings;
    settings.remove(QStringLiteral("user/display_name"));
    settings.remove(QStringLiteral("user/display_name_aliases"));

    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    store.setCurrentUserName(QStringLiteral("Alice"));

    const auto localPageId = store.createPage(QStringLiteral("Local"), QString(), QString(), 0, 0);
    REQUIRE_FALSE(localPageId.isEmpty());

    QVariantList incoming;
    incoming.append(makePage(QStringLiteral("remote-page"),
                             QStringLiteral("Remote"),
                             QStringLiteral("2026-01-12 00:00:00.000"),
                             QStringLiteral("Body"),
                             QStringLiteral("Bob"),
                             QStringLiteral("Bob")));
    store.applyPageUpdates(incoming);

    store.setCurrentUserName(QStringLiteral("Alicia"));

    const auto pages = store.getAllPages();
    bool sawLocal = false;
    bool sawRemote = false;
    for (const auto& entry : pages) {
        const auto page = entry.toMap();
        if (page.value(QStringLiteral("pageId")).toString() == localPageId) {
            sawLocal = true;
            REQUIRE_FALSE(page.value(QStringLiteral("isShared")).toBool());
        }
        if (page.value(QStringLiteral("pageId")).toString() == QStringLiteral("remote-page")) {
            sawRemote = true;
            REQUIRE(page.value(QStringLiteral("isShared")).toBool());
        }
    }
    REQUIRE(sawLocal);
    REQUIRE(sawRemote);
}

TEST_CASE("DataStore: shared users are stored for share pairing", "[qml][datastore][share]") {
    EnvVarGuard pathGuard("ZINC_DB_PATH");
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    qputenv("ZINC_DB_PATH", dir.filePath(QStringLiteral("shared-users.db")).toUtf8());

    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    REQUIRE(store.getSharedUsers().isEmpty());

    store.saveSharedUser(QStringLiteral("Alice"), QStringLiteral("Alice's Laptop"));
    store.saveSharedUser(QStringLiteral("Bob"), QStringLiteral("Bob's Phone"));
    store.saveSharedUser(QStringLiteral("Alice"), QStringLiteral("Alice's Tablet"));

    const auto users = store.getSharedUsers();
    REQUIRE(users.size() == 2);

    bool sawAlice = false;
    bool sawBob = false;
    for (const auto& entry : users) {
        const auto user = entry.toMap();
        if (user.value(QStringLiteral("displayName")).toString() == QStringLiteral("Alice")) {
            sawAlice = true;
            REQUIRE(user.value(QStringLiteral("deviceName")).toString() == QStringLiteral("Alice's Tablet"));
            REQUIRE_FALSE(user.value(QStringLiteral("pairedAt")).toString().isEmpty());
            REQUIRE_FALSE(user.value(QStringLiteral("updatedAt")).toString().isEmpty());
        }
        if (user.value(QStringLiteral("displayName")).toString() == QStringLiteral("Bob")) {
            sawBob = true;
        }
    }
    REQUIRE(sawAlice);
    REQUIRE(sawBob);
}

TEST_CASE("DataStore: removing a shared contact revokes its shares", "[qml][datastore][share]") {
    EnvVarGuard pathGuard("ZINC_DB_PATH");
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    qputenv("ZINC_DB_PATH", dir.filePath(QStringLiteral("remove-shared-contact.db")).toUtf8());

    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    const auto pageId = store.createPage(QStringLiteral("Private after block"), {}, {}, 0, 0);
    const auto notebookId = store.createNotebook(QStringLiteral("Shared notebook"));
    const auto notebookPage =
        store.createPage(QStringLiteral("Notebook page"), {}, notebookId, 0, 0);
    REQUIRE_FALSE(pageId.isEmpty());
    REQUIRE_FALSE(notebookPage.isEmpty());

    store.saveSharedContact(
        QStringLiteral("blocked-contact"), QStringLiteral("Blocked User"),
        QStringLiteral("Blocked Device"), QStringLiteral("share-channel"),
        QStringLiteral("127.0.0.1"), 47888);
    store.setPageShareAccess(pageId, QStringLiteral("blocked-contact"), QStringLiteral("view"));
    store.setNotebookShareAccess(
        notebookId, QStringLiteral("blocked-contact"), QStringLiteral("view"));
    REQUIRE(store.getSharedUsers().size() == 1);
    REQUIRE(store.getSharePagesForContact(QStringLiteral("blocked-contact")).size() == 2);

    const auto incomingPayload =
        store.getSharePagesForContact(QStringLiteral("blocked-contact")).first().toMap();
    store.applyIncomingSharedPages(
        QStringLiteral("blocked-contact"), QVariantList{incomingPayload});
    QString incomingMirrorId;
    for (const auto& entry : store.getAllPages()) {
        const auto page = entry.toMap();
        if (page.value(QStringLiteral("sourcePageId")).toString()
            == incomingPayload.value(QStringLiteral("sourcePageId")).toString()) {
            incomingMirrorId = page.value(QStringLiteral("pageId")).toString();
        }
    }
    REQUIRE_FALSE(incomingMirrorId.isEmpty());

    QSignalSpy removalReadySpy(
        &store, &zinc::ui::DataStore::sharedContactRevocationReady);
    QSignalSpy revokedSpy(
        &store, &zinc::ui::DataStore::incomingSharedPageRevoked);
    store.removeSharedContact(QStringLiteral("blocked-contact"));

    REQUIRE(store.getSharedUsers().isEmpty());
    REQUIRE(store.getSharePagesForContact(QStringLiteral("blocked-contact")).isEmpty());
    REQUIRE(store.getPendingShareRevocations(QStringLiteral("blocked-contact")).size() == 2);
    REQUIRE(store.pageShareState(incomingMirrorId)
                .value(QStringLiteral("shareState")).toString()
            == QStringLiteral("revoked"));
    REQUIRE(removalReadySpy.count() == 1);
    REQUIRE(revokedSpy.count() == 1);
}

TEST_CASE("DataStore: incoming shared pages can be frozen and duplicated", "[qml][datastore][share]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto pageId = store.createPage(QStringLiteral("Design notes"), QString(), QString(), 0, 0);
    REQUIRE_FALSE(pageId.isEmpty());
    store.savePageContentMarkdown(pageId, QStringLiteral("Shared content"));
    store.setIncomingPageShare(pageId, QStringLiteral("origin-page-42"),
                               QStringLiteral("Alice"), QStringLiteral("view"));

    auto state = store.pageShareState(pageId);
    REQUIRE(state.value(QStringLiteral("isIncomingSharedPage")).toBool());
    REQUIRE(state.value(QStringLiteral("isReadOnly")).toBool());
    REQUIRE(state.value(QStringLiteral("shareState")).toString() == QStringLiteral("active"));
    REQUIRE(state.value(QStringLiteral("sourcePageId")).toString() == QStringLiteral("origin-page-42"));

    store.savePageContentMarkdown(pageId, QStringLiteral("Attempted overwrite"));
    REQUIRE(store.getPageContentMarkdown(pageId) == QStringLiteral("Shared content"));

    const auto copyId = store.duplicateIncomingSharedPage(pageId);
    REQUIRE_FALSE(copyId.isEmpty());
    REQUIRE(store.pageShareState(copyId).value(QStringLiteral("isIncomingSharedPage")).toBool() == false);
    REQUIRE(store.getPageContentMarkdown(copyId) == QStringLiteral("Shared content"));

    store.freezeIncomingPageShare(pageId);
    state = store.pageShareState(pageId);
    REQUIRE(state.value(QStringLiteral("shareState")).toString() == QStringLiteral("frozen"));
    REQUIRE_FALSE(state.value(QStringLiteral("isReadOnly")).toBool());
}

TEST_CASE("DataStore: page share ACL sends only granted pages and imports a mirror", "[qml][datastore][share]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    store.setCurrentUserName(QStringLiteral("Alice"));

    const auto pageId = store.createPage(QStringLiteral("Private plan"), QString(), QString(), 0, 0);
    REQUIRE_FALSE(pageId.isEmpty());
    store.savePageContentMarkdown(pageId, QStringLiteral("Owner content"));
    store.setPageShareAccess(pageId, QStringLiteral("contact-alice"), QStringLiteral("view"));

    const auto outgoing = store.getSharePagesForContact(QStringLiteral("contact-alice"));
    REQUIRE(outgoing.size() == 1);
    const auto shared = outgoing.first().toMap();
    REQUIRE(shared.value(QStringLiteral("sourcePageId")).toString() == pageId);
    REQUIRE(shared.value(QStringLiteral("shareAccessMode")).toString() == QStringLiteral("view"));
    REQUIRE(shared.value(QStringLiteral("shareOwnerName")).toString() == QStringLiteral("Alice"));

    store.applyIncomingSharedPages(QStringLiteral("contact-bob"), outgoing);
    bool foundMirror = false;
    for (const auto& entry : store.getAllPages()) {
        const auto page = entry.toMap();
        if (page.value(QStringLiteral("sourcePageId")).toString() != pageId) continue;
        foundMirror = true;
        REQUIRE(page.value(QStringLiteral("isIncomingSharedPage")).toBool());
        REQUIRE(page.value(QStringLiteral("isReadOnly")).toBool());
        REQUIRE(page.value(QStringLiteral("shareOwnerContactId")).toString() == QStringLiteral("contact-bob"));
        REQUIRE(page.value(QStringLiteral("shareOwnerName")).toString() == QStringLiteral("Alice"));
        REQUIRE(store.getPageContentMarkdown(page.value(QStringLiteral("pageId")).toString())
                == QStringLiteral("Owner content"));
    }
    REQUIRE(foundMirror);

    store.freezeIncomingSharedPages(QStringLiteral("contact-bob"),
                                    QVariantList{pageId});
    bool sawFrozenMirror = false;
    for (const auto& entry : store.getAllPages()) {
        const auto page = entry.toMap();
        if (page.value(QStringLiteral("sourcePageId")).toString() != pageId) continue;
        sawFrozenMirror = true;
        REQUIRE(page.value(QStringLiteral("shareState")).toString() == QStringLiteral("frozen"));
    }
    REQUIRE(sawFrozenMirror);

    store.revokePageShareAccess(pageId, QStringLiteral("contact-alice"));
    REQUIRE(store.getPendingShareRevocations(QStringLiteral("contact-alice"))
            == QVariantList{pageId});
}

TEST_CASE("DataStore: incoming ACL revocation hides a mirror and permits an explicit reshare",
          "[qml][datastore][share]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    REQUIRE(store.schemaVersion() == zinc::ui::DataStore::kCurrentSchemaVersion);
    store.setCurrentUserName(QStringLiteral("Alice"));

    const auto pageId =
        store.createPage(QStringLiteral("Temporary access"), QString(), QString(), 0, 0);
    REQUIRE_FALSE(pageId.isEmpty());
    store.setPageShareAccess(pageId, QStringLiteral("contact-alice"), QStringLiteral("view"));
    const auto outgoing = store.getSharePagesForContact(QStringLiteral("contact-alice"));
    REQUIRE(outgoing.size() == 1);

    store.applyIncomingSharedPages(QStringLiteral("contact-bob"), outgoing);
    QString mirrorPageId;
    for (const auto& entry : store.getAllPages()) {
        const auto page = entry.toMap();
        if (page.value(QStringLiteral("sourcePageId")).toString() == pageId) {
            mirrorPageId = page.value(QStringLiteral("pageId")).toString();
            break;
        }
    }
    REQUIRE_FALSE(mirrorPageId.isEmpty());
    const auto activeState = store.pageShareState(mirrorPageId);
    REQUIRE(activeState.value(QStringLiteral("shareState")).toString()
            == QStringLiteral("active"));
    REQUIRE(activeState.value(QStringLiteral("shareOwnerContactId")).toString()
            == QStringLiteral("contact-bob"));

    QSignalSpy revokedSpy(&store, &zinc::ui::DataStore::incomingSharedPageRevoked);
    store.revokeIncomingSharedPages(
        QStringLiteral("contact-bob"), QVariantList{pageId});

    REQUIRE(revokedSpy.count() == 1);
    REQUIRE(revokedSpy.first().first().toString() == mirrorPageId);
    const auto revokedState = store.pageShareState(mirrorPageId);
    REQUIRE(revokedState.value(QStringLiteral("shareState")).toString()
            == QStringLiteral("revoked"));
    REQUIRE(revokedState.value(QStringLiteral("isReadOnly")).toBool());

    store.applyIncomingSharedPages(QStringLiteral("contact-bob"), outgoing);
    REQUIRE(store.pageShareState(mirrorPageId).value(QStringLiteral("shareState")).toString()
            == QStringLiteral("active"));
}

TEST_CASE("DataStore: collaborator edits update only an actively granted owner page",
          "[qml][datastore][share]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto ownerPageId =
        store.createPage(QStringLiteral("Editable page"), QString(), QString(), 0, 0);
    REQUIRE_FALSE(ownerPageId.isEmpty());
    store.savePageContentMarkdown(ownerPageId, QStringLiteral("Owner content"));
    store.setPageShareAccess(
        ownerPageId, QStringLiteral("mobile-contact"), QStringLiteral("edit"));

    const auto ownerPayload =
        store.getSharePagesForContact(QStringLiteral("mobile-contact"));
    REQUIRE(ownerPayload.size() == 1);
    REQUIRE(ownerPayload.first().toMap()
                .value(QStringLiteral("sharePayloadKind")).toString()
            == QStringLiteral("ownerShare"));

    store.applyIncomingSharedPages(QStringLiteral("desktop-contact"), ownerPayload);
    QString mirrorPageId;
    for (const auto& entry : store.getAllPages()) {
        const auto page = entry.toMap();
        if (page.value(QStringLiteral("sourcePageId")).toString() == ownerPageId) {
            mirrorPageId = page.value(QStringLiteral("pageId")).toString();
        }
    }
    REQUIRE_FALSE(mirrorPageId.isEmpty());
    store.savePageContentMarkdown(mirrorPageId, QStringLiteral("Mobile edit"));

    const auto collaboratorPayload =
        store.getSharePagesForContact(QStringLiteral("desktop-contact"));
    REQUIRE(collaboratorPayload.size() == 1);
    REQUIRE(collaboratorPayload.first().toMap()
                .value(QStringLiteral("sharePayloadKind")).toString()
            == QStringLiteral("collaboratorEdit"));

    store.applyIncomingSharedPages(
        QStringLiteral("mobile-contact"), collaboratorPayload);
    REQUIRE(store.getPageContentMarkdown(ownerPageId) == QStringLiteral("Mobile edit"));

    store.revokePageShareAccess(ownerPageId, QStringLiteral("mobile-contact"));
    auto lateEdit = collaboratorPayload.first().toMap();
    lateEdit[QStringLiteral("contentMarkdown")] = QStringLiteral("Late mobile edit");
    const auto pageCountBeforeLateEdit = store.getAllPages().size();
    store.applyIncomingSharedPages(
        QStringLiteral("mobile-contact"), QVariantList{lateEdit});

    REQUIRE(store.getPageContentMarkdown(ownerPageId) == QStringLiteral("Mobile edit"));
    REQUIRE(store.getAllPages().size() == pageCountBeforeLateEdit);
}

TEST_CASE("DataStore: share ACL grants can be listed and revoked by item", "[qml][datastore][share]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    store.saveSharedContact(
        QStringLiteral("contact-alice"), QStringLiteral("Alice"),
        QStringLiteral("Alice Phone"), QStringLiteral("channel-alice"),
        QStringLiteral("192.168.1.20"), 47888);
    const auto notebookId = store.createNotebook(QStringLiteral("Team notes"));
    const auto notebookPage =
        store.createPage(QStringLiteral("Notebook page"), QString(), notebookId, 0, 0);
    const auto directPage =
        store.createPage(QStringLiteral("Direct page"), QString(), QString(), 0, 0);

    store.setNotebookShareAccess(
        notebookId, QStringLiteral("contact-alice"), QStringLiteral("edit"));
    store.setPageShareAccess(
        notebookPage, QStringLiteral("contact-alice"), QStringLiteral("view"));
    store.setPageShareAccess(
        directPage, QStringLiteral("contact-alice"), QStringLiteral("view"));

    const auto notebookGrants = store.getNotebookShareGrants(notebookId);
    REQUIRE(notebookGrants.size() == 1);
    REQUIRE(notebookGrants.first().toMap().value(QStringLiteral("displayName")).toString()
            == QStringLiteral("Alice"));
    REQUIRE(notebookGrants.first().toMap().value(QStringLiteral("accessMode")).toString()
            == QStringLiteral("edit"));

    const auto pageGrants = store.getPageShareGrants(directPage);
    REQUIRE(pageGrants.size() == 1);
    REQUIRE(pageGrants.first().toMap().value(QStringLiteral("contactId")).toString()
            == QStringLiteral("contact-alice"));
    REQUIRE(pageGrants.first().toMap().value(QStringLiteral("accessMode")).toString()
            == QStringLiteral("view"));

    store.revokePageShareAccess(notebookPage, QStringLiteral("contact-alice"));
    REQUIRE_FALSE(store.getPendingShareRevocations(QStringLiteral("contact-alice"))
                  .contains(notebookPage));

    store.revokeNotebookShareAccess(notebookId, QStringLiteral("contact-alice"));
    REQUIRE(store.getNotebookShareGrants(notebookId).isEmpty());
    REQUIRE(store.getPendingShareRevocations(QStringLiteral("contact-alice"))
            .contains(notebookPage));

    store.revokePageShareAccess(directPage, QStringLiteral("contact-alice"));
    REQUIRE(store.getPageShareGrants(directPage).isEmpty());
    REQUIRE(store.getPendingShareRevocations(QStringLiteral("contact-alice"))
            .contains(directPage));
}

TEST_CASE("DataStore: outgoing share grants are listed for the page tree", "[qml][datastore][share]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    // Leave no grants behind for later tests that share this database.
    const auto cleanup = qScopeGuard([&] { store.resetDatabase(); });

    store.saveSharedContact(
        QStringLiteral("contact-alice"), QStringLiteral("Alice"),
        QStringLiteral("Alice Phone"), QStringLiteral("channel-alice"),
        QStringLiteral("192.168.1.20"), 47888);
    const auto notebookId = store.createNotebook(QStringLiteral("Team notes"));
    const auto parentPage =
        store.createPage(QStringLiteral("Shared Lists"), QString(), QString(), 0, 0);
    const auto childPage = store.createPage(
        QStringLiteral("Grocery List"), parentPage,
        store.getPage(parentPage).value(QStringLiteral("notebookId")).toString(), 1, 0);

    REQUIRE(store.getOutgoingShareGrants().isEmpty());

    store.setPageShareAccess(
        parentPage, QStringLiteral("contact-alice"), QStringLiteral("edit"), true);
    store.setNotebookShareAccess(
        notebookId, QStringLiteral("contact-alice"), QStringLiteral("view"));
    // Grants for contacts that are no longer paired still list, named by their id.
    store.setPageShareAccess(
        childPage, QStringLiteral("contact-gone"), QStringLiteral("view"));

    QStringList rows;
    for (const auto& value : store.getOutgoingShareGrants()) {
        const auto grant = value.toMap();
        rows.append(grant.value(QStringLiteral("kind")).toString() + QLatin1Char(' ')
                    + grant.value(QStringLiteral("id")).toString() + QLatin1Char(' ')
                    + grant.value(QStringLiteral("contactId")).toString() + QLatin1Char(' ')
                    + grant.value(QStringLiteral("displayName")).toString() + QLatin1Char(' ')
                    + grant.value(QStringLiteral("accessMode")).toString());
    }
    rows.sort();
    QStringList expected{
        QStringLiteral("notebook ") + notebookId + QStringLiteral(" contact-alice Alice view"),
        QStringLiteral("page ") + parentPage + QStringLiteral(" contact-alice Alice edit"),
        QStringLiteral("page ") + childPage + QStringLiteral(" contact-alice Alice edit"),
        QStringLiteral("page ") + childPage + QStringLiteral(" contact-gone contact-gone view"),
    };
    expected.sort();
    REQUIRE(rows == expected);
}

TEST_CASE("DataStore: saveSharedContact keeps distinct contacts with the same display name", "[qml][datastore][share]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    const auto cleanup = qScopeGuard([&] { store.resetDatabase(); });

    store.saveSharedContact(
        QStringLiteral("contact-one"), QStringLiteral("Raleigh"),
        QStringLiteral("Laptop"), QStringLiteral("channel-1"),
        QStringLiteral("10.0.0.1"), 47888);
    store.saveSharedContact(
        QStringLiteral("contact-two"), QStringLiteral("Raleigh"),
        QStringLiteral("thirdStone"), QStringLiteral("channel-2"),
        QStringLiteral("10.0.0.2"), 47888);
    store.saveSharedContact(
        QStringLiteral("contact-three"), QStringLiteral("Raleigh"),
        QStringLiteral("thirdStone"), QStringLiteral("channel-3"),
        QStringLiteral("10.0.0.3"), 47888);
    store.saveSharedContact(
        QStringLiteral("contact-daemon"), QStringLiteral("This Device"),
        QStringLiteral("vps-0b71770b"), QStringLiteral("channel-4"),
        QStringLiteral("100.74.156.123"), 47888);

    const auto users = store.getSharedUsers();
    QMap<QString, QString> nameById;
    for (const auto& entry : users) {
        const auto m = entry.toMap();
        nameById.insert(m.value(QStringLiteral("contactId")).toString(),
                        m.value(QStringLiteral("displayName")).toString());
    }
    CHECK(nameById.value(QStringLiteral("contact-one")) == QStringLiteral("Raleigh"));
    CHECK(nameById.value(QStringLiteral("contact-two")) == QStringLiteral("Raleigh (thirdStone)"));
    CHECK(nameById.value(QStringLiteral("contact-three")) == QStringLiteral("Raleigh (2)"));
    CHECK(nameById.value(QStringLiteral("contact-daemon")) == QStringLiteral("vps-0b71770b"));
    store.removeSharedContact(QStringLiteral("contact-one"));
    store.removeSharedContact(QStringLiteral("contact-two"));
    store.removeSharedContact(QStringLiteral("contact-three"));
    store.removeSharedContact(QStringLiteral("contact-daemon"));
}

TEST_CASE("DataStore: individual page shares do not disclose notebook metadata", "[qml][datastore][share][privacy]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto notebookId = store.createNotebook(QStringLiteral("Secret notebook"));
    const auto pageId =
        store.createPage(QStringLiteral("Shared page"), QString(), notebookId, 0, 0);
    store.setPageShareAccess(
        pageId, QStringLiteral("contact-alice"), QStringLiteral("view"));

    auto outgoing = store.getSharePagesForContact(QStringLiteral("contact-alice"));
    REQUIRE(outgoing.size() == 1);
    auto payload = outgoing.first().toMap();
    REQUIRE(payload.value(QStringLiteral("shareSourceNotebookId")).toString().isEmpty());
    REQUIRE(payload.value(QStringLiteral("shareSourceNotebookName")).toString().isEmpty());
    REQUIRE(payload.value(QStringLiteral("notebookId")).toString().isEmpty());

    store.setNotebookShareAccess(
        notebookId, QStringLiteral("contact-alice"), QStringLiteral("view"));
    outgoing = store.getSharePagesForContact(QStringLiteral("contact-alice"));
    REQUIRE(outgoing.size() == 1);
    payload = outgoing.first().toMap();
    REQUIRE(payload.value(QStringLiteral("shareSourceNotebookId")).toString() == notebookId);
    REQUIRE(payload.value(QStringLiteral("shareSourceNotebookName")).toString()
            == QStringLiteral("Secret notebook"));
}

TEST_CASE("DataStore: notebook share ACL includes pages added later", "[qml][datastore][share]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto notebookId = store.createNotebook(QStringLiteral("Team notes"));
    const auto firstPage = store.createPage(QStringLiteral("First"), QString(), notebookId, 0, 0);
    REQUIRE_FALSE(firstPage.isEmpty());
    const auto childPage = store.createPage(QStringLiteral("Child"), firstPage, notebookId, 1, 1);
    REQUIRE_FALSE(childPage.isEmpty());
    store.setNotebookShareAccess(notebookId, QStringLiteral("contact-alice"), QStringLiteral("edit"));

    const auto laterPage = store.createPage(QStringLiteral("Later"), QString(), notebookId, 0, 1);
    REQUIRE_FALSE(laterPage.isEmpty());

    const auto outgoing = store.getSharePagesForContact(QStringLiteral("contact-alice"));
    QSet<QString> sourceIds;
    QVariantMap childPayload;
    for (const auto& entry : outgoing) {
        const auto payload = entry.toMap();
        sourceIds.insert(payload.value(QStringLiteral("sourcePageId")).toString());
        if (payload.value(QStringLiteral("sourcePageId")).toString() == childPage) childPayload = payload;
    }
    REQUIRE(sourceIds.contains(firstPage));
    REQUIRE(sourceIds.contains(childPage));
    REQUIRE(sourceIds.contains(laterPage));
    REQUIRE(childPayload.value(QStringLiteral("shareSourceNotebookId")).toString() == notebookId);
    REQUIRE(childPayload.value(QStringLiteral("shareSourceNotebookName")).toString() == QStringLiteral("Team notes"));
    REQUIRE(childPayload.value(QStringLiteral("shareSourceParentPageId")).toString() == firstPage);
}

TEST_CASE("DataStore: page sync preserves remote authorship", "[qml][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QVariantList incoming;
    incoming.append(makePage(QStringLiteral("p-author"),
                             QStringLiteral("Remote"),
                             QStringLiteral("2026-01-12 00:00:00.000"),
                             QStringLiteral("Body"),
                             QStringLiteral("Alice"),
                             QStringLiteral("Bob")));
    store.applyPageUpdates(incoming);

    const auto page = store.getPage(QStringLiteral("p-author"));
    REQUIRE(page.value("createdBy").toString() == QStringLiteral("Alice"));
    REQUIRE(page.value("lastUpdatedBy").toString() == QStringLiteral("Bob"));

    const auto syncPages = store.getPagesForSync();
    bool found = false;
    for (const auto& entry : syncPages) {
        const auto row = entry.toMap();
        if (row.value("pageId").toString() != QStringLiteral("p-author")) continue;
        REQUIRE(row.value("createdBy").toString() == QStringLiteral("Alice"));
        REQUIRE(row.value("lastUpdatedBy").toString() == QStringLiteral("Bob"));
        found = true;
        break;
    }
    REQUIRE(found);
}

TEST_CASE("DataStore: page full width persists per page and syncs", "[qml][datastore][sync][full-width]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto pageId = QStringLiteral("p_wide");
    store.applyPageUpdates({makePage(pageId, QStringLiteral("Wide"),
                                     QStringLiteral("2026-01-01 00:00:01.000"), QStringLiteral("Body"))});
    store.applyPageUpdates({makePage(QStringLiteral("p_narrow"), QStringLiteral("Narrow"),
                                     QStringLiteral("2026-01-01 00:00:01.000"), QStringLiteral("Body"))});
    REQUIRE_FALSE(store.getPage(pageId).value(QStringLiteral("fullWidth")).toBool());
    REQUIRE(store.fullWidthPageIds().isEmpty());

    const auto manifestHash = [&](const QString& id) {
        for (const auto& entry : store.getPageManifest()) {
            const auto row = entry.toMap();
            if (row.value(QStringLiteral("pageId")).toString() == id) return row.value(QStringLiteral("contentHash")).toString();
        }
        return QString();
    };
    // Narrow pages keep the legacy manifest hash so older peers do not resend every page.
    const auto legacyHash = QString::fromLatin1(QCryptographicHash::hash(
        QStringLiteral("Wide\n📄\nBody").toUtf8(), QCryptographicHash::Md5).toHex());
    REQUIRE(manifestHash(pageId) == legacyHash);

    // Setting the same value is a no-op.
    store.setPageFullWidth(pageId, false);
    REQUIRE(store.getPendingPagesForSync().isEmpty());

    const auto before = updatedAtForPage(store, pageId);
    store.setPageFullWidth(pageId, true);
    REQUIRE(store.getPage(pageId).value(QStringLiteral("fullWidth")).toBool());
    REQUIRE(store.fullWidthPageIds() == QStringList{pageId});
    REQUIRE(updatedAtForPage(store, pageId) > before);
    REQUIRE(manifestHash(pageId) != legacyHash);

    const auto pending = store.getPendingPagesForSync();
    REQUIRE(pending.size() == 1);
    REQUIRE(pending.constFirst().toMap().value(QStringLiteral("fullWidth")).toBool());
    bool sentInFullSync = false;
    for (const auto& entry : store.getPagesForSyncFiltered({})) {
        const auto row = entry.toMap();
        if (row.value(QStringLiteral("pageId")).toString() == pageId) sentInFullSync = row.value(QStringLiteral("fullWidth")).toBool();
    }
    REQUIRE(sentInFullSync);
    store.markPagesAsSynced({pageId});

    // A remote device turning it off applies even though title and content are unchanged.
    auto remoteNarrow = makePage(pageId, QStringLiteral("Wide"), QStringLiteral("2027-01-01 00:00:01.000"), QStringLiteral("Body"));
    remoteNarrow.insert(QStringLiteral("fullWidth"), false);
    store.applyPageUpdates({remoteNarrow});
    REQUIRE_FALSE(store.getPage(pageId).value(QStringLiteral("fullWidth")).toBool());

    auto remoteWide = makePage(pageId, QStringLiteral("Wide"), QStringLiteral("2027-01-01 00:00:02.000"), QStringLiteral("Body"));
    remoteWide.insert(QStringLiteral("fullWidth"), true);
    store.applyPageUpdates({remoteWide});
    REQUIRE(store.fullWidthPageIds() == QStringList{pageId});

    // Peers that predate the field omit it; that must not reset the page.
    store.applyPageUpdates({makePage(pageId, QStringLiteral("Wide"),
                                     QStringLiteral("2027-01-01 00:00:03.000"), QStringLiteral("Edited"))});
    REQUIRE(store.getPageContentMarkdown(pageId) == QStringLiteral("Edited"));
    REQUIRE(store.getPage(pageId).value(QStringLiteral("fullWidth")).toBool());

    // Saving the page from the editor without the field keeps it too.
    auto saved = store.getPage(pageId);
    saved.remove(QStringLiteral("fullWidth"));
    saved.insert(QStringLiteral("contentMarkdown"), QStringLiteral("Saved"));
    store.savePage(saved);
    REQUIRE(store.getPage(pageId).value(QStringLiteral("fullWidth")).toBool());
}

TEST_CASE("DataStore: re-applying the same deleted pages is a no-op", "[qml][datastore][perf]") {
    QSettings settings;
    settings.remove(QStringLiteral("sync/deleted_pages_retention"));

    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QVariantList pages;
    pages.append(makePage("redel_a", QStringLiteral("A"), QStringLiteral("2026-01-11 00:00:00.000")));
    store.applyPageUpdates(pages);

    QVariantList deletedPages;
    for (const auto& id : {QStringLiteral("redel_a"), QStringLiteral("redel_missing")}) {
        QVariantMap deleted;
        deleted.insert(QStringLiteral("pageId"), id);
        deleted.insert(QStringLiteral("deletedAt"), QStringLiteral("2026-01-11 00:00:20.000"));
        deletedPages.append(deleted);
    }

    QSignalSpy firstSpy(&store, &zinc::ui::DataStore::pagesChanged);
    store.applyDeletedPageUpdates(deletedPages);
    REQUIRE(firstSpy.count() == 1);
    REQUIRE(titleForPage(store, "redel_a").isEmpty());
    REQUIRE(deletedPagePresent(store, "redel_a"));
    REQUIRE(deletedPagePresent(store, "redel_missing"));

    QSignalSpy repeatSpy(&store, &zinc::ui::DataStore::pagesChanged);
    store.applyDeletedPageUpdates(deletedPages);
    REQUIRE(repeatSpy.count() == 0);
}

TEST_CASE("DataStore: deletion records for pages that never existed do not emit pagesChanged", "[qml][datastore][perf]") {
    QSettings settings;
    settings.remove(QStringLiteral("sync/deleted_pages_retention"));

    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QVariantList deletedPages;
    QVariantMap deleted;
    deleted.insert(QStringLiteral("pageId"), QStringLiteral("never_here"));
    deleted.insert(QStringLiteral("deletedAt"), QStringLiteral("2026-01-11 00:00:20.000"));
    deletedPages.append(deleted);

    QSignalSpy spy(&store, &zinc::ui::DataStore::pagesChanged);
    store.applyDeletedPageUpdates(deletedPages);
    REQUIRE(spy.count() == 0);
    // The record is still kept so the deletion keeps propagating and blocks resurrection.
    REQUIRE(deletedPagePresent(store, "never_here"));
}

TEST_CASE("DataStore: incoming content-only edits do not emit pagesChanged", "[qml][datastore][perf]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QSignalSpy newPageSpy(&store, &zinc::ui::DataStore::pagesChanged);
    store.applyPageUpdates({makePage("typing", QStringLiteral("Typing"),
                                     QStringLiteral("2026-01-11 00:00:00.000"),
                                     QStringLiteral("a"))});
    REQUIRE(newPageSpy.count() == 1);

    QSignalSpy pagesSpy(&store, &zinc::ui::DataStore::pagesChanged);
    QSignalSpy contentSpy(&store, &zinc::ui::DataStore::pageContentChanged);
    store.applyPageUpdates({makePage("typing", QStringLiteral("Typing"),
                                     QStringLiteral("2026-01-11 00:00:01.000"),
                                     QStringLiteral("ab"))});
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("typing")) == QStringLiteral("ab"));
    REQUIRE(contentSpy.count() == 1);
    REQUIRE(pagesSpy.count() == 0);

    QSignalSpy renameSpy(&store, &zinc::ui::DataStore::pagesChanged);
    store.applyPageUpdates({makePage("typing", QStringLiteral("Renamed"),
                                     QStringLiteral("2026-01-11 00:00:02.000"),
                                     QStringLiteral("ab"))});
    REQUIRE(renameSpy.count() == 1);

    auto moved = makePage("typing", QStringLiteral("Renamed"),
                          QStringLiteral("2026-01-11 00:00:03.000"),
                          QStringLiteral("ab"));
    moved.insert("sortOrder", 5);
    QSignalSpy moveSpy(&store, &zinc::ui::DataStore::pagesChanged);
    store.applyPageUpdates({moved});
    REQUIRE(moveSpy.count() == 1);
}

TEST_CASE("DataStore: incoming move or reorder with unchanged content is applied", "[qml][datastore][sync]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    store.applyPageUpdates({makePage("parent", QStringLiteral("Parent"),
                                     QStringLiteral("2026-01-12 00:00:00.000"),
                                     QStringLiteral("p"))});
    store.applyPageUpdates({makePage("child", QStringLiteral("Child"),
                                     QStringLiteral("2026-01-12 00:00:00.000"),
                                     QStringLiteral("c"))});

    auto reordered = makePage("child", QStringLiteral("Child"),
                              QStringLiteral("2026-01-12 00:00:01.000"),
                              QStringLiteral("c"));
    reordered.insert("sortOrder", 3);
    QSignalSpy reorderSpy(&store, &zinc::ui::DataStore::pagesChanged);
    store.applyPageUpdates({reordered});
    REQUIRE(store.getPage(QStringLiteral("child")).value("sortOrder").toInt() == 3);
    REQUIRE(reorderSpy.count() == 1);

    auto moved = reordered;
    moved.insert("updatedAt", QStringLiteral("2026-01-12 00:00:02.000"));
    moved.insert("parentId", QStringLiteral("parent"));
    moved.insert("depth", 1);
    QSignalSpy moveSpy(&store, &zinc::ui::DataStore::pagesChanged);
    store.applyPageUpdates({moved});
    const auto child = store.getPage(QStringLiteral("child"));
    REQUIRE(child.value("parentId").toString() == QStringLiteral("parent"));
    REQUIRE(child.value("depth").toInt() == 1);
    REQUIRE(moveSpy.count() == 1);

    // Re-delivering the same update stays a no-op.
    QSignalSpy repeatSpy(&store, &zinc::ui::DataStore::pagesChanged);
    store.applyPageUpdates({moved});
    REQUIRE(repeatSpy.count() == 0);
}

namespace {

// Page left in a store that holds `local` and then receives `remote` under the same timestamp.
QVariantMap equalTimestampPageOutcome(QVariantMap local, QVariantMap remote) {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    const auto ts = QStringLiteral("2026-10-17 11:35:39.938");
    local.insert("updatedAt", ts);
    remote.insert("updatedAt", ts);
    store.applyPageUpdates({local});
    store.applyPageUpdates({remote});
    REQUIRE_FALSE(store.hasPageConflict(local.value("pageId").toString()));
    return store.getPage(local.value("pageId").toString());
}

} // namespace

TEST_CASE("DataStore: equal updatedAt metadata divergence converges on both peers", "[qml][datastore][sync]") {
    const auto body = QStringLiteral("Same body");

    const auto titleA = makePage("p_meta", QStringLiteral("Alpha"), QString(), body);
    const auto titleB = makePage("p_meta", QStringLiteral("Beta"), QString(), body);
    REQUIRE(equalTimestampPageOutcome(titleA, titleB).value("title")
            == equalTimestampPageOutcome(titleB, titleA).value("title"));

    auto movedA = makePage("p_meta", QStringLiteral("Page"), QString(), body);
    auto movedB = movedA;
    movedA.insert("sortOrder", 1);
    movedB.insert("sortOrder", 2);
    REQUIRE(equalTimestampPageOutcome(movedA, movedB).value("sortOrder")
            == equalTimestampPageOutcome(movedB, movedA).value("sortOrder"));
}

namespace {

QStringList g_capturedLogLines;

void captureLogLine(QtMsgType, const QMessageLogContext&, const QString& message) {
    g_capturedLogLines.append(message);
}

} // namespace

TEST_CASE("DataStore: routine sync reads do not log without sync debugging", "[qml][datastore][sync][perf]") {
    REQUIRE_FALSE(qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC"));
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    store.applyPageUpdates({makePage("p_log", QStringLiteral("Page"),
                                     QStringLiteral("2026-01-12 00:00:00.000"),
                                     QStringLiteral("Body"))});

    g_capturedLogLines.clear();
    const auto previous = qInstallMessageHandler(captureLogLine);
    store.getPendingPagesForSync();
    const auto manifest = store.getPageManifest();
    store.getPagesForSyncFiltered(manifest);
    store.getAttachmentsForSyncFiltered({});
    qInstallMessageHandler(previous);

    INFO(g_capturedLogLines.join(QLatin1Char('\n')).toStdString());
    REQUIRE(g_capturedLogLines.isEmpty());
}

TEST_CASE("DataStore: page share includes child pages only when requested", "[qml][datastore][share]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    store.setCurrentUserName(QStringLiteral("Alice"));

    const auto parentId = store.createPage(QStringLiteral("Parent"), QString(), QString(), 0, 0);
    const auto childId = store.createPage(QStringLiteral("Child"), parentId, QString(), 1, 0);
    const auto grandchildId = store.createPage(QStringLiteral("Grandchild"), childId, QString(), 2, 0);
    const auto otherId = store.createPage(QStringLiteral("Other"), QString(), QString(), 0, 1);
    REQUIRE_FALSE(grandchildId.isEmpty());
    REQUIRE_FALSE(otherId.isEmpty());

    const auto sharedSourceIds = [&store](const QString& contactId) {
        QSet<QString> ids;
        for (const auto& entry : store.getSharePagesForContact(contactId)) {
            ids.insert(entry.toMap().value(QStringLiteral("sourcePageId")).toString());
        }
        return ids;
    };

    store.setPageShareAccess(parentId, QStringLiteral("only-parent"), QStringLiteral("view"));
    REQUIRE(sharedSourceIds(QStringLiteral("only-parent")) == QSet<QString>{parentId});

    store.setPageShareAccess(parentId, QStringLiteral("with-children"), QStringLiteral("edit"), true);
    REQUIRE(sharedSourceIds(QStringLiteral("with-children"))
            == QSet<QString>{parentId, childId, grandchildId});
    for (const auto& entry : store.getSharePagesForContact(QStringLiteral("with-children"))) {
        REQUIRE(entry.toMap().value(QStringLiteral("shareAccessMode")).toString() == QStringLiteral("edit"));
    }
}

TEST_CASE("DataStore: incoming shared child pages nest under their shared parent", "[qml][datastore][share]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    store.setCurrentUserName(QStringLiteral("Alice"));

    const auto parentId = store.createPage(QStringLiteral("Parent"), QString(), QString(), 0, 0);
    const auto childId = store.createPage(QStringLiteral("Child"), parentId, QString(), 1, 0);
    store.setPageShareAccess(parentId, QStringLiteral("contact-alice"), QStringLiteral("view"), true);
    auto outgoing = store.getSharePagesForContact(QStringLiteral("contact-alice"));
    REQUIRE(outgoing.size() == 2);
    // Deliver the child first; the receiver must still nest it under the parent mirror.
    std::sort(outgoing.begin(), outgoing.end(), [](const QVariant& a, const QVariant& b) {
        return a.toMap().value(QStringLiteral("depth")).toInt() > b.toMap().value(QStringLiteral("depth")).toInt();
    });

    store.applyIncomingSharedPages(QStringLiteral("contact-bob"), outgoing);
    // Owner and receiver share one store here, so find mirrors by their source id.
    const auto mirrorOf = [&store](const QString& sourceId) {
        for (const auto& entry : store.getAllPages()) {
            const auto page = entry.toMap();
            if (page.value(QStringLiteral("isIncomingSharedPage")).toBool() &&
                page.value(QStringLiteral("sourcePageId")).toString() == sourceId) {
                return page.value(QStringLiteral("pageId")).toString();
            }
        }
        return QString();
    };
    const auto parentMirrorId = mirrorOf(parentId);
    const auto childMirrorId = mirrorOf(childId);
    REQUIRE_FALSE(parentMirrorId.isEmpty());
    REQUIRE_FALSE(childMirrorId.isEmpty());
    REQUIRE(store.getPage(childMirrorId).value(QStringLiteral("parentId")).toString() == parentMirrorId);
}

TEST_CASE("DataStore: resolvePageLink reports local, shared, revoked and unshared targets", "[qml][datastore][share]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto localId = store.createPage(QStringLiteral("Local"), QString(), QString(), 0, 0);
    auto resolved = store.resolvePageLink(localId);
    REQUIRE(resolved.value(QStringLiteral("status")).toString() == QStringLiteral("ok"));
    REQUIRE(resolved.value(QStringLiteral("pageId")).toString() == localId);

    resolved = store.resolvePageLink(QStringLiteral("11111111-2222-3333-4444-555555555555"));
    REQUIRE(resolved.value(QStringLiteral("status")).toString() == QStringLiteral("notShared"));
    REQUIRE(resolved.value(QStringLiteral("pageId")).toString().isEmpty());

    const auto sourceId = QStringLiteral("aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee");
    store.applyIncomingSharedPages(QStringLiteral("contact-bob"),
                                   QVariantList{QVariantMap{
                                       {QStringLiteral("sourcePageId"), sourceId},
                                       {QStringLiteral("sharePayloadKind"), QStringLiteral("ownerShare")},
                                       {QStringLiteral("title"), QStringLiteral("Shared")},
                                       {QStringLiteral("shareAccessMode"), QStringLiteral("view")},
                                       {QStringLiteral("shareOwnerName"), QStringLiteral("Bob")},
                                       {QStringLiteral("updatedAt"), QStringLiteral("2026-01-01T00:00:00.000Z")},
                                   }});
    resolved = store.resolvePageLink(sourceId);
    REQUIRE(resolved.value(QStringLiteral("status")).toString() == QStringLiteral("ok"));
    const auto mirrorId = resolved.value(QStringLiteral("pageId")).toString();
    REQUIRE_FALSE(mirrorId.isEmpty());
    REQUIRE(mirrorId != sourceId);

    store.revokeIncomingSharedPages(QStringLiteral("contact-bob"), QVariantList{sourceId});
    resolved = store.resolvePageLink(sourceId);
    REQUIRE(resolved.value(QStringLiteral("status")).toString() == QStringLiteral("revoked"));
    REQUIRE(store.resolvePageLink(mirrorId).value(QStringLiteral("status")).toString() == QStringLiteral("revoked"));
}

// plan/language-providers.md, milestone 3: a page with an external REPL cell syncs through the
// ordinary page path, and a peer without the package (or with it disabled) carries it along as a
// plain code block: edits to other blocks, and to the cell's own text, leave the fence intact,
// and the page returns to the first device unchanged.
TEST_CASE("DataStore: a page with an external REPL cell round-trips through a peer lacking the package",
          "[qml][datastore][sync][extension-install]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    zinc::ui::MarkdownBlocks codec;

    const QString fence = QStringLiteral("zinc-repl:org.example.python-repl/python");
    // The canonical form Zinc stores (with its block header), as device A would save it.
    const QString original = codec.serialize(codec.parse(
        QStringLiteral("Intro\n\n```") + fence + QStringLiteral("\nx = 41\nx + 1\n```\n\nOutro")));
    REQUIRE(original.contains("```" + fence + "\nx = 41\nx + 1\n```"));
    store.applyPageUpdates({makePage(QStringLiteral("device-a"), QStringLiteral("Notes"),
                                     QStringLiteral("2026-03-01 00:00:01.000"), original)});

    // Device B receives the page as its own copy (the sync payload carries the Markdown as is).
    QVariantMap incoming = makePage("device-b", "Notes", "2026-03-01 00:00:02.000", original);
    store.applyPageUpdates({incoming});
    REQUIRE(store.getPageContentMarkdown(QStringLiteral("device-b")) == original);

    // B has no provider for the fence: the cell is a code block whose language is the fence.
    QVariantList blocks = codec.parse(store.getPageContentMarkdown(QStringLiteral("device-b")));
    REQUIRE(blocks.size() == 3);
    CHECK(blocks[1].toMap().value("blockType").toString() == "code");
    CHECK(blocks[1].toMap().value("language").toString() == fence);
    CHECK(codec.serialize(blocks) == original);  // opening and saving unchanged changes nothing

    // B edits another block and the cell's text; the fence stays.
    QVariantMap outro = blocks[2].toMap();
    outro["content"] = QStringLiteral("Outro, edited on B");
    blocks[2] = outro;
    QVariantMap cell = blocks[1].toMap();
    cell["content"] = QStringLiteral("x = 41\nx + 2");
    blocks[1] = cell;
    const QString edited = codec.serialize(blocks);
    CHECK(edited.contains("```" + fence + "\nx = 41\nx + 2\n```"));
    store.savePageContentMarkdown(QStringLiteral("device-b"), edited);  // B's local save, then its sync
    const auto back = store.getPendingPagesForSync();
    QVariantMap returning;
    for (const QVariant& p : back) {
        if (p.toMap().value("pageId").toString() == "device-b") returning = p.toMap();
    }
    REQUIRE_FALSE(returning.isEmpty());  // B has something to send back

    // Device A applies B's result: same page, fence intact.
    returning["pageId"] = QStringLiteral("device-a");  // B's payload (a patch or the full text), as received by A
    store.applyPageUpdates({returning});
    const QString onA = store.getPageContentMarkdown(QStringLiteral("device-a"));
    CHECK(onA == edited);
    const QVariantList onABlocks = codec.parse(onA);
    REQUIRE(onABlocks.size() == 3);
    CHECK(onABlocks[1].toMap().value("language").toString() == fence);
}

// ---------------------------------------------------------------------------------------------
// Two devices exchanging snapshots. A DataStore owns one SQLite connection, so a device is a
// database file that is opened for the duration of each step.
// ---------------------------------------------------------------------------------------------
namespace {

struct SimDevice {
    QString dbPath;

    template <typename F>
    auto run(F&& f) const {
        EnvVarGuard guard("ZINC_DB_PATH");
        qputenv("ZINC_DB_PATH", dbPath.toUtf8());
        zinc::ui::DataStore store;
        REQUIRE(store.initialize());
        return f(store);
    }

    void reset() const {
        run([](zinc::ui::DataStore& s) { REQUIRE(s.resetDatabase()); return 0; });
    }
};

QVariantMap entryForPage(const QVariantList& pages, const QString& pageId) {
    for (const auto& e : pages) {
        if (e.toMap().value(QStringLiteral("pageId")).toString() == pageId) return e.toMap();
    }
    return {};
}

// What the sender's next push carries (a patch or full text), marked as sent.
QVariantMap takePending(const SimDevice& from, const QString& pageId) {
    return from.run([&](zinc::ui::DataStore& s) {
        const auto row = entryForPage(s.getPendingPagesForSync(), pageId);
        if (!row.isEmpty()) s.markPendingPagesSynced({row});
        return row;
    });
}

// The full-content fallback a peer sends when it rejects a patch.
QVariantMap fullSnapshot(const SimDevice& from, const QString& pageId) {
    return from.run([&](zinc::ui::DataStore& s) { return entryForPage(s.getPagesForSync(), pageId); });
}

void deliver(const SimDevice& to, const QVariantMap& row) {
    REQUIRE_FALSE(row.isEmpty());
    to.run([&](zinc::ui::DataStore& s) { s.applyPageUpdates({row}); return 0; });
}

// A patch built on a base the receiver does not hold is rejected; the sender then falls back to
// the full text, as the sync controller does.
void deliverPending(const SimDevice& from, const SimDevice& to, const QString& pageId) {
    const auto row = takePending(from, pageId);
    REQUIRE_FALSE(row.isEmpty());
    const bool rejected = to.run([&](zinc::ui::DataStore& s) {
        QSignalSpy spy(&s, &zinc::ui::DataStore::pageContentPatchRejected);
        s.applyPageUpdates({row});
        return spy.count() > 0;
    });
    if (rejected) deliver(to, fullSnapshot(from, pageId));
}

QString mdOf(const SimDevice& d, const QString& id) {
    return d.run([&](zinc::ui::DataStore& s) { return s.getPageContentMarkdown(id); });
}
QString titleOf(const SimDevice& d, const QString& id) {
    return d.run([&](zinc::ui::DataStore& s) { return titleForPage(s, id); });
}
bool hasConflict(const SimDevice& d, const QString& id) {
    return d.run([&](zinc::ui::DataStore& s) { return s.hasPageConflict(id); });
}
void edit(const SimDevice& d, const QString& id, const QString& md) {
    QTest::qSleep(5);
    d.run([&](zinc::ui::DataStore& s) { REQUIRE(s.savePageContentMarkdown(id, md)); return 0; });
}
void rename(const SimDevice& d, const QString& id, const QString& title) {
    QTest::qSleep(5);
    d.run([&](zinc::ui::DataStore& s) { REQUIRE(s.renamePage(id, title)); return 0; });
}

// A creates the page and pushes it to B; afterwards both hold `md`.
void createOnAAndSync(const SimDevice& a, const SimDevice& b, const QString& id, const QString& md) {
    a.run([&](zinc::ui::DataStore& s) {
        s.saveAllPages({makePage(id, QStringLiteral("Page"), QString(), md)});
        return 0;
    });
    edit(a, id, md + QStringLiteral("\n"));
    edit(a, id, md);
    auto row = takePending(a, id);
    if (row.isEmpty()) row = fullSnapshot(a, id);
    deliver(b, row);
    REQUIRE(mdOf(b, id) == md);
}

struct SimPair {
    QTemporaryDir dir;
    SimDevice a, b;
    SimPair() {
        a.dbPath = dir.filePath(QStringLiteral("a.db"));
        b.dbPath = dir.filePath(QStringLiteral("b.db"));
        a.reset();
        b.reset();
    }
};

QString doc4(const QString& l1, const QString& l4) {
    return QStringLiteral("%1\nline two\nline three\n%2\n").arg(l1, l4);
}

} // namespace

TEST_CASE("sync sim: creator's older offline edit merges with the peer's newer non-overlapping edit",
          "[qml][datastore][sync][conflict-sim]") {
    SimPair p;
    REQUIRE(p.dir.isValid());
    const auto id = QStringLiteral("sim_creator_merge");
    createOnAAndSync(p.a, p.b, id, doc4(QStringLiteral("one"), QStringLiteral("four")));

    edit(p.a, id, doc4(QStringLiteral("one-A"), QStringLiteral("four")));      // older
    edit(p.b, id, doc4(QStringLiteral("one"), QStringLiteral("four-B")));      // newer
    deliverPending(p.b, p.a, id);

    CHECK_FALSE(hasConflict(p.a, id));
    CHECK(mdOf(p.a, id) == doc4(QStringLiteral("one-A"), QStringLiteral("four-B")));
}

TEST_CASE("sync sim: creator's older offline edit raises a conflict instead of being overwritten",
          "[qml][datastore][sync][conflict-sim]") {
    SimPair p;
    REQUIRE(p.dir.isValid());
    const auto id = QStringLiteral("sim_creator_conflict");
    createOnAAndSync(p.a, p.b, id, doc4(QStringLiteral("one"), QStringLiteral("four")));

    const auto aText = doc4(QStringLiteral("one-A"), QStringLiteral("four"));
    edit(p.a, id, aText);                                                       // older
    edit(p.b, id, doc4(QStringLiteral("one-B"), QStringLiteral("four")));      // newer
    deliverPending(p.b, p.a, id);

    CHECK(hasConflict(p.a, id));
    CHECK(mdOf(p.a, id) == aText);   // nothing overwritten silently
}

TEST_CASE("sync sim: an unacknowledged creator still never loses an offline edit",
          "[qml][datastore][sync][conflict-sim]") {
    // Legacy rows and pushes whose acknowledgement never ran have no sync base. Unsent local
    // edits against a different newer remote must not be dropped.
    SimPair p;
    REQUIRE(p.dir.isValid());
    const auto id = QStringLiteral("sim_no_base");
    const auto base = doc4(QStringLiteral("one"), QStringLiteral("four"));
    createOnAAndSync(p.a, p.b, id, base);
    p.a.run([&](zinc::ui::DataStore& s) {
        QSqlQuery q(QSqlDatabase::database(QStringLiteral("zinc_datastore"), false));
        REQUIRE(q.exec(QStringLiteral("UPDATE pages SET last_synced_at='', last_synced_title='', "
                                      "last_synced_content_markdown='' WHERE id='%1'").arg(id)));
        Q_UNUSED(s);
        return 0;
    });
    const auto aText = doc4(QStringLiteral("one-A"), QStringLiteral("four"));
    edit(p.a, id, aText);
    edit(p.b, id, doc4(QStringLiteral("one-B"), QStringLiteral("four")));
    deliverPending(p.b, p.a, id);

    CHECK(hasConflict(p.a, id));
    CHECK(mdOf(p.a, id) == aText);
}

TEST_CASE("sync sim: a peer echoing our already-sent edit with its own on top is not a conflict",
          "[qml][datastore][sync][conflict-sim]") {
    SimPair p;
    REQUIRE(p.dir.isValid());
    const auto id = QStringLiteral("sim_echo");
    createOnAAndSync(p.a, p.b, id, doc4(QStringLiteral("one"), QStringLiteral("four")));

    edit(p.a, id, doc4(QStringLiteral("one-A"), QStringLiteral("four")));
    deliverPending(p.a, p.b, id);                       // B has A's edit
    edit(p.b, id, doc4(QStringLiteral("one-A"), QStringLiteral("four-B")));
    deliverPending(p.b, p.a, id);

    CHECK_FALSE(hasConflict(p.a, id));
    CHECK(mdOf(p.a, id) == doc4(QStringLiteral("one-A"), QStringLiteral("four-B")));
}

TEST_CASE("sync sim: both devices learn of a conflict and one resolution converges them",
          "[qml][datastore][sync][conflict-sim]") {
    const bool aResolves = GENERATE(true, false);
    const auto resolution = GENERATE(QStringLiteral("local"), QStringLiteral("remote"));
    CAPTURE(aResolves, resolution);

    SimPair p;
    REQUIRE(p.dir.isValid());
    const auto id = QStringLiteral("sim_converge");
    createOnAAndSync(p.a, p.b, id, doc4(QStringLiteral("one"), QStringLiteral("four")));

    const auto aText = doc4(QStringLiteral("one-A"), QStringLiteral("four"));
    const auto bText = doc4(QStringLiteral("one-B"), QStringLiteral("four"));
    edit(p.a, id, aText);   // older
    edit(p.b, id, bText);   // newer

    // Both snapshots cross in flight.
    const auto fromA = fullSnapshot(p.a, id);
    const auto fromB = fullSnapshot(p.b, id);
    deliver(p.b, fromA);
    deliver(p.a, fromB);

    REQUIRE(hasConflict(p.a, id));
    REQUIRE(hasConflict(p.b, id));
    CHECK(mdOf(p.a, id) == aText);   // each side keeps its text until resolved
    CHECK(mdOf(p.b, id) == bText);

    const auto& resolver = aResolves ? p.a : p.b;
    const auto& other = aResolves ? p.b : p.a;
    const auto expected = (resolution == QStringLiteral("local"))
        ? (aResolves ? aText : bText)
        : (aResolves ? bText : aText);
    resolver.run([&](zinc::ui::DataStore& s) { s.resolvePageConflict(id, resolution); return 0; });
    CHECK_FALSE(hasConflict(resolver, id));
    deliverPending(resolver, other, id);

    CHECK_FALSE(hasConflict(p.a, id));
    CHECK_FALSE(hasConflict(p.b, id));
    CHECK(mdOf(p.a, id) == expected);
    CHECK(mdOf(p.b, id) == expected);
    // Nothing is left to bounce back and reopen anything.
    CHECK(entryForPage(other.run([](zinc::ui::DataStore& s) { return s.getPendingPagesForSync(); }), id).isEmpty());
    CHECK(entryForPage(resolver.run([](zinc::ui::DataStore& s) { return s.getPendingPagesForSync(); }), id).isEmpty());
    // Replaying the resolution (a re-sent snapshot) is harmless on both sides.
    deliver(other, fullSnapshot(resolver, id));
    deliver(resolver, fullSnapshot(other, id));
    CHECK_FALSE(hasConflict(p.a, id));
    CHECK_FALSE(hasConflict(p.b, id));
    CHECK(mdOf(p.a, id) == mdOf(p.b, id));
}

TEST_CASE("sync sim: renaming and editing on both devices converges after Try merge without a second conflict",
          "[qml][datastore][sync][conflict-sim][title]") {
    const bool aResolves = GENERATE(true, false);
    CAPTURE(aResolves);
    SimPair p;
    REQUIRE(p.dir.isValid());
    const auto id = QStringLiteral("sim_title_merge");
    createOnAAndSync(p.a, p.b, id, doc4(QStringLiteral("one"), QStringLiteral("four")));

    rename(p.a, id, QStringLiteral("Repro A"));
    edit(p.a, id, doc4(QStringLiteral("one-A"), QStringLiteral("four")));
    rename(p.b, id, QStringLiteral("Repro B"));
    edit(p.b, id, doc4(QStringLiteral("one"), QStringLiteral("four-B")));

    const auto fromA = fullSnapshot(p.a, id);
    const auto fromB = fullSnapshot(p.b, id);
    deliver(p.b, fromA);
    deliver(p.a, fromB);
    REQUIRE(hasConflict(p.a, id));
    REQUIRE(hasConflict(p.b, id));

    const auto& resolver = aResolves ? p.a : p.b;
    const auto& other = aResolves ? p.b : p.a;
    resolver.run([&](zinc::ui::DataStore& s) { s.resolvePageConflict(id, QStringLiteral("merge")); return 0; });
    const auto resolvedTitle = titleOf(resolver, id);
    deliverPending(resolver, other, id);

    CHECK_FALSE(hasConflict(p.a, id));
    CHECK_FALSE(hasConflict(p.b, id));
    CHECK(titleOf(p.a, id) == resolvedTitle);
    CHECK(titleOf(p.b, id) == resolvedTitle);
    CHECK(resolvedTitle.count(QStringLiteral("Repro A")) == 1);
    CHECK(resolvedTitle.count(QStringLiteral("Repro B")) == 1);
    CHECK(mdOf(p.a, id) == doc4(QStringLiteral("one-A"), QStringLiteral("four-B")));
    CHECK(mdOf(p.b, id) == mdOf(p.a, id));
}

TEST_CASE("sync sim: a merged title from a peer is accepted without a new conflict",
          "[qml][datastore][sync][conflict-sim][title]") {
    // The device that never saw the first conflict (it was offline) receives the resolution.
    SimPair p;
    REQUIRE(p.dir.isValid());
    const auto id = QStringLiteral("sim_title_late");
    createOnAAndSync(p.a, p.b, id, doc4(QStringLiteral("one"), QStringLiteral("four")));

    rename(p.a, id, QStringLiteral("Repro A"));
    edit(p.a, id, doc4(QStringLiteral("one-A"), QStringLiteral("four")));
    rename(p.b, id, QStringLiteral("Repro B"));
    edit(p.b, id, doc4(QStringLiteral("one"), QStringLiteral("four-B")));

    deliver(p.a, fullSnapshot(p.b, id));
    REQUIRE(hasConflict(p.a, id));
    p.a.run([&](zinc::ui::DataStore& s) { s.resolvePageConflict(id, QStringLiteral("merge")); return 0; });
    const auto resolvedTitle = titleOf(p.a, id);
    deliverPending(p.a, p.b, id);   // B never received A's earlier snapshot

    CHECK_FALSE(hasConflict(p.b, id));
    CHECK(titleOf(p.b, id) == resolvedTitle);
    CHECK(mdOf(p.b, id) == mdOf(p.a, id));
}

TEST_CASE("sync sim: both devices appending different blocks keep both and converge",
          "[qml][datastore][sync][conflict-sim]") {
    SimPair p;
    REQUIRE(p.dir.isValid());
    const auto id = QStringLiteral("sim_append");
    const auto base = QStringLiteral("First paragraph\n\nSecond paragraph");
    createOnAAndSync(p.a, p.b, id, base);

    edit(p.a, id, base + QStringLiteral("\n\nSouvenirs: matcha."));
    edit(p.b, id, base + QStringLiteral("\n\nCheck passport expiry."));

    const auto fromA = fullSnapshot(p.a, id);
    const auto fromB = fullSnapshot(p.b, id);
    deliver(p.a, fromB);
    deliver(p.b, fromA);
    // The merge each side computes is sent on; deliver whatever either has pending.
    const auto pa = takePending(p.a, id);
    const auto pb = takePending(p.b, id);
    if (!pa.isEmpty()) deliver(p.b, pa);
    if (!pb.isEmpty()) deliver(p.a, pb);

    CHECK_FALSE(hasConflict(p.a, id));
    CHECK_FALSE(hasConflict(p.b, id));
    const auto merged = mdOf(p.a, id);
    CHECK(merged == mdOf(p.b, id));
    CHECK(merged.contains(QStringLiteral("Souvenirs: matcha.")));
    CHECK(merged.contains(QStringLiteral("Check passport expiry.")));
    CHECK(merged.contains(QStringLiteral("Second paragraph")));
}

// ---------------------------------------------------------------------------------------------
// Two users sharing one page (shared users, not devices): each holds its own page ID. The
// payload exchange below is what ShareContactService sends and applies.
// ---------------------------------------------------------------------------------------------
namespace {

constexpr auto kMaya = "contact-maya";
constexpr auto kSam = "contact-sam";

QVariantList sharePayload(const SimDevice& from, const QString& toContact) {
    return from.run([&](zinc::ui::DataStore& s) { return s.getSharePagesForContact(toContact); });
}

// Applies the payload and reports whether the receiver auto-merged (and must send its result back).
bool applyShare(const SimDevice& to, const QString& fromContact, const QVariantList& payload) {
    return to.run([&](zinc::ui::DataStore& s) {
        QSignalSpy merged(&s, &zinc::ui::DataStore::pagesAutoMerged);
        s.applyIncomingSharedPages(fromContact, payload);
        return merged.count() > 0;
    });
}

QString mirrorIdOn(const SimDevice& d, const QString& sourceId) {
    return d.run([&](zinc::ui::DataStore& s) {
        for (const auto& e : s.getAllPages()) {
            if (e.toMap().value(QStringLiteral("sourcePageId")).toString() == sourceId)
                return e.toMap().value(QStringLiteral("pageId")).toString();
        }
        return QString();
    });
}

struct SharedPair {
    SimPair p;
    QString mayaId = QStringLiteral("shared_trip");
    QString samId;
    void setup(const QString& md) {
        REQUIRE(p.dir.isValid());
        p.a.run([&](zinc::ui::DataStore& s) {
            s.setCurrentUserName(QStringLiteral("Maya"));
            s.saveAllPages({makePage(mayaId, QStringLiteral("Weekend trip plan"), QString(), md)});
            REQUIRE(s.savePageContentMarkdown(mayaId, md + QStringLiteral("\n")));
            REQUIRE(s.savePageContentMarkdown(mayaId, md));
            s.setPageShareAccess(mayaId, QString::fromLatin1(kSam), QStringLiteral("edit"));
            return 0;
        });
        p.b.run([](zinc::ui::DataStore& s) { s.setCurrentUserName(QStringLiteral("Sam")); return 0; });
        applyShare(p.b, QString::fromLatin1(kMaya), sharePayload(p.a, QString::fromLatin1(kSam)));
        samId = mirrorIdOn(p.b, mayaId);
        REQUIRE_FALSE(samId.isEmpty());
        REQUIRE(mdOf(p.b, samId) == md);
        // Sam's side acknowledges (Sam sends back the unchanged page once).
        applyShare(p.a, QString::fromLatin1(kSam), sharePayload(p.b, QString::fromLatin1(kMaya)));
    }
    // One reconnect: both send their page, each applies the other's, and every receiver that
    // merged sends its result back (what ShareContactService does after an auto-merge).
    void reconnect(bool mayaFirst) {
        const auto fromMaya = sharePayload(p.a, QString::fromLatin1(kSam));
        const auto fromSam = sharePayload(p.b, QString::fromLatin1(kMaya));
        bool samMerged = false, mayaMerged = false;
        if (mayaFirst) {
            samMerged = applyShare(p.b, QString::fromLatin1(kMaya), fromMaya);
            mayaMerged = applyShare(p.a, QString::fromLatin1(kSam), fromSam);
        } else {
            mayaMerged = applyShare(p.a, QString::fromLatin1(kSam), fromSam);
            samMerged = applyShare(p.b, QString::fromLatin1(kMaya), fromMaya);
        }
        if (samMerged) applyShare(p.a, QString::fromLatin1(kSam), sharePayload(p.b, QString::fromLatin1(kMaya)));
        if (mayaMerged) applyShare(p.b, QString::fromLatin1(kMaya), sharePayload(p.a, QString::fromLatin1(kSam)));
    }
};

} // namespace

TEST_CASE("shared pages: different-line offline edits converge on both users without a conflict",
          "[qml][datastore][sync][share][shared-merge]") {
    const bool mayaEditsFirst = GENERATE(true, false);
    const bool mayaApplyFirst = GENERATE(true, false);
    SharedPair sp;
    sp.setup(doc4(QStringLiteral("one"), QStringLiteral("four")));

    const auto mayaText = doc4(QStringLiteral("one-Maya"), QStringLiteral("four"));
    const auto samText = doc4(QStringLiteral("one"), QStringLiteral("four-Sam"));
    if (mayaEditsFirst) {
        edit(sp.p.a, sp.mayaId, mayaText);
        edit(sp.p.b, sp.samId, samText);
    } else {
        edit(sp.p.b, sp.samId, samText);
        edit(sp.p.a, sp.mayaId, mayaText);
    }
    sp.reconnect(mayaApplyFirst);

    CHECK_FALSE(hasConflict(sp.p.a, sp.mayaId));
    CHECK_FALSE(hasConflict(sp.p.b, sp.samId));
    const auto expected = doc4(QStringLiteral("one-Maya"), QStringLiteral("four-Sam"));
    CHECK(mdOf(sp.p.a, sp.mayaId) == expected);
    CHECK(mdOf(sp.p.b, sp.samId) == expected);
}

TEST_CASE("shared pages: same-line offline edits raise a conflict on both users",
          "[qml][datastore][sync][share][shared-merge]") {
    const bool mayaEditsFirst = GENERATE(true, false);
    SharedPair sp;
    sp.setup(doc4(QStringLiteral("one"), QStringLiteral("four")));

    if (mayaEditsFirst) {
        edit(sp.p.a, sp.mayaId, doc4(QStringLiteral("one-Maya"), QStringLiteral("four")));
        edit(sp.p.b, sp.samId, doc4(QStringLiteral("one-Sam"), QStringLiteral("four")));
    } else {
        edit(sp.p.b, sp.samId, doc4(QStringLiteral("one-Sam"), QStringLiteral("four")));
        edit(sp.p.a, sp.mayaId, doc4(QStringLiteral("one-Maya"), QStringLiteral("four")));
    }
    sp.reconnect(true);

    CHECK(hasConflict(sp.p.a, sp.mayaId));
    CHECK(hasConflict(sp.p.b, sp.samId));
}

TEST_CASE("DataStore: user name override and fallback precedence", "[qml][datastore][share][user-profile]") {
    SettingsKeyGuard userNameGuard(QStringLiteral("user/display_name"));
    SettingsKeyGuard deviceNameGuard(QStringLiteral("sync/device_name"));
    QSettings settings;
    settings.remove(QStringLiteral("user/display_name"));
    settings.setValue(QStringLiteral("sync/device_name"), QStringLiteral("DeviceName"));

    zinc::ui::DataStore store;
    QSignalSpy changed(&store, &zinc::ui::DataStore::currentUserNameChanged);

    CHECK(store.currentUserName() == QStringLiteral("DeviceName"));

    store.setUserNameFallback(QStringLiteral("FallbackName"));
    CHECK(store.currentUserName() == QStringLiteral("FallbackName"));
    CHECK(changed.count() == 1);

    // Setting QSettings user/display_name beats the fallback.
    settings.setValue(QStringLiteral("user/display_name"), QStringLiteral("SettingsName"));
    CHECK(store.currentUserName() == QStringLiteral("SettingsName"));

    // Override beats QSettings user/display_name.
    store.setUserNameOverride(QStringLiteral("OverrideName"));
    CHECK(store.currentUserName() == QStringLiteral("OverrideName"));
    CHECK(changed.count() == 2);

    // Setting the same override does not emit again.
    store.setUserNameOverride(QStringLiteral("  OverrideName  "));
    CHECK(changed.count() == 2);

    // Clearing the override falls back to QSettings user/display_name.
    store.setUserNameOverride(QString());
    CHECK(store.currentUserName() == QStringLiteral("SettingsName"));
    CHECK(changed.count() == 3);

    // Clearing QSettings falls back to m_userNameFallback.
    settings.remove(QStringLiteral("user/display_name"));
    CHECK(store.currentUserName() == QStringLiteral("FallbackName"));

    // Clearing fallback falls back to device name.
    store.setUserNameFallback(QString());
    CHECK(store.currentUserName() == QStringLiteral("DeviceName"));
    CHECK(changed.count() == 4);
}

TEST_CASE("DataStore: saveSharedContact is a no-op when disambiguated contact is unchanged",
          "[qml][datastore][share]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    const auto cleanup = qScopeGuard([&] { store.resetDatabase(); });

    store.saveSharedContact(
        QStringLiteral("contact-a"), QStringLiteral("Alex"),
        QStringLiteral("Laptop"), QStringLiteral("ch-a"),
        QStringLiteral("10.0.0.1"), 47888);
    store.saveSharedContact(
        QStringLiteral("contact-b"), QStringLiteral("Alex"),
        QStringLiteral("Server"), QStringLiteral("ch-b"),
        QStringLiteral("10.0.0.2"), 47888);

    QSignalSpy changed(&store, &zinc::ui::DataStore::sharedUsersChanged);
    // Re-saving contact-b with its base name ("Alex") resolves to "Alex (Server)" — unchanged row.
    store.saveSharedContact(
        QStringLiteral("contact-b"), QStringLiteral("Alex"),
        QStringLiteral("Server"), QStringLiteral("ch-b"),
        QStringLiteral("10.0.0.2"), 47888);
    CHECK(changed.count() == 0);

    // Changing contact-b's display name updates the row and emits once.
    store.saveSharedContact(
        QStringLiteral("contact-b"), QStringLiteral("Zinc Server"),
        QStringLiteral("Server"), QStringLiteral("ch-b"),
        QStringLiteral("10.0.0.2"), 47888);
    CHECK(changed.count() == 1);

    QString updatedName;
    for (const auto& entry : store.getSharedUsers()) {
        const auto m = entry.toMap();
        if (m.value(QStringLiteral("contactId")).toString() == QStringLiteral("contact-b")) {
            updatedName = m.value(QStringLiteral("displayName")).toString();
        }
    }
    CHECK(updatedName == QStringLiteral("Zinc Server"));

    store.removeSharedContact(QStringLiteral("contact-a"));
    store.removeSharedContact(QStringLiteral("contact-b"));
}
