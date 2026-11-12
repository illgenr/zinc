#include <catch2/catch_test_macros.hpp>

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QSettings>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>

#include "ui/DataStore.hpp"

// Page trash (docs/page-trash-spec.md): deleting a page moves it, its child pages and its history
// to Trash on this device; restore, purge and retention are local; deletion records never expire.

namespace {

using zinc::ui::DataStore;

class EnvVarGuard {
public:
    explicit EnvVarGuard(const char* name)
        : name_(name), old_(qgetenv(name)), had_(qEnvironmentVariableIsSet(name)) {}
    ~EnvVarGuard() {
        if (had_) qputenv(name_.constData(), old_);
        else qunsetenv(name_.constData());
    }

private:
    QByteArray name_;
    QByteArray old_;
    bool had_ = false;
};

// A store on its own database file, so each test starts empty and never sees another test's data.
struct IsolatedDb {
    EnvVarGuard guard{"ZINC_DB_PATH"};
    QTemporaryDir dir;
    QString path(const QString& name = QStringLiteral("trash.db")) const { return dir.filePath(name); }
    void use(const QString& name = QStringLiteral("trash.db")) const { qputenv("ZINC_DB_PATH", path(name).toUtf8()); }
};

struct RestoreTrashRetention {
    QSettings settings;
    QVariant previous = settings.value("Workspace/trashRetentionDays");
    ~RestoreTrashRetention() {
        if (previous.isValid()) settings.setValue("Workspace/trashRetentionDays", previous);
        else settings.remove("Workspace/trashRetentionDays");
    }
};

struct RestoreHistoryDefault {
    QSettings settings;
    QVariant previous = settings.value("history/default_days");
    ~RestoreHistoryDefault() {
        if (previous.isValid()) settings.setValue("history/default_days", previous);
        else settings.remove("history/default_days");
    }
};

QSqlDatabase db() { return QSqlDatabase::database(QStringLiteral("zinc_datastore")); }

void sql(const QString& text, const QVariantList& binds = {}) {
    QSqlQuery query(db());
    REQUIRE(query.prepare(text));
    for (const auto& bind : binds) query.addBindValue(bind);
    INFO(text.toStdString());
    const bool ok = query.exec();
    INFO(query.lastError().text().toStdString());
    REQUIRE(ok);
}

QVariant scalar(const QString& text, const QVariantList& binds = {}) {
    QSqlQuery query(db());
    REQUIRE(query.prepare(text));
    for (const auto& bind : binds) query.addBindValue(bind);
    INFO(text.toStdString());
    const bool ok = query.exec();
    INFO(query.lastError().text().toStdString());
    REQUIRE(ok);
    REQUIRE(query.next());
    return query.value(0);
}

int count(const QString& text, const QVariantList& binds = {}) { return scalar(text, binds).toInt(); }

// A fresh database is seeded with the default pages; tests start from an empty page list.
void clearSeededPages() {
    for (const auto* table : {"pages", "trashed_pages", "deleted_pages", "pending_page_sync"}) {
        sql(QStringLiteral("DELETE FROM %1").arg(QLatin1String(table)));
    }
}

QVariantMap pageById(const QVariantList& pages, const QString& id) {
    for (const auto& entry : pages) {
        const auto page = entry.toMap();
        if (page.value(QStringLiteral("pageId")).toString() == id) return page;
    }
    return {};
}

bool hasPage(DataStore& store, const QString& id) { return !pageById(store.getAllPages(), id).isEmpty(); }

QVariantMap trashItem(DataStore& store, const QString& id) { return pageById(store.trashedPages(), id); }

bool deletionRecorded(DataStore& store, const QString& id) {
    return !pageById(store.getDeletedPagesForSync(), id).isEmpty();
}

QVariantMap treePage(const QString& id, const QString& title, const QString& notebookId,
                     const QString& parentId, int depth, int sortOrder) {
    return QVariantMap{{"pageId", id}, {"title", title}, {"notebookId", notebookId},
                       {"parentId", parentId}, {"depth", depth}, {"sortOrder", sortOrder}};
}

// Notebook "nb" holding: parent (0) > child (1) > grandchild (2), and sibling (0).
QString seedTree(DataStore& store) {
    const auto nb = store.createNotebook(QStringLiteral("Work"));
    store.saveAllPages({treePage("parent", "Parent", nb, "", 0, 5),
                        treePage("child", "Child", nb, "parent", 1, 0),
                        treePage("grandchild", "Grandchild", nb, "child", 2, 0),
                        treePage("sibling", "Sibling", nb, "", 0, 9)});
    store.savePageContentMarkdown(QStringLiteral("parent"), QStringLiteral("Parent body"));
    store.savePageContentMarkdown(QStringLiteral("child"), QStringLiteral("Child body"));
    store.savePageContentMarkdown(QStringLiteral("grandchild"), QStringLiteral("Grandchild body"));
    return nb;
}

void capture(DataStore& store) { REQUIRE(QMetaObject::invokeMethod(&store, "capturePageHistory")); }

QVariantList history(DataStore& store, const QString& page) {
    QVariantList result;
    REQUIRE(QMetaObject::invokeMethod(&store, "getPageHistory", Q_RETURN_ARG(QVariantList, result),
                                      Q_ARG(QString, page)));
    return result;
}

} // namespace

// ---------------------------------------------------------------- Phase 1: migration and storage

TEST_CASE("Page trash: migration 29 upgrades a schema 28 database without losing pages or history",
          "[qml][datastore][page-trash]") {
    RestoreHistoryDefault historyDefault;
    IsolatedDb isolated;
    REQUIRE(isolated.dir.isValid());
    isolated.use();
    {
        DataStore store;
        REQUIRE(store.initialize());
        clearSeededPages();
        REQUIRE(store.setProperty("pageHistoryDefaultDays", 7));
        const auto nb = store.createNotebook(QStringLiteral("Old"));
        store.saveAllPages({treePage("old-page", "Old page", nb, "", 0, 0)});
        store.savePageContentMarkdown(QStringLiteral("old-page"), QStringLiteral("first"));
        capture(store);
        store.savePageContentMarkdown(QStringLiteral("old-page"), QStringLiteral("second"));
        capture(store);
        REQUIRE(history(store, QStringLiteral("old-page")).size() == 2);
        // Turn the file back into a schema 28 database: no trash table, the history trigger present.
        sql(QStringLiteral("DROP TABLE trashed_pages"));
        sql(QStringLiteral(R"SQL(CREATE TRIGGER delete_page_history AFTER DELETE ON pages BEGIN
                DELETE FROM page_history_entries WHERE page_id = OLD.id;
                DELETE FROM page_history_state WHERE page_id = OLD.id;
                DELETE FROM page_history_settings WHERE page_id = OLD.id;
            END)SQL"));
        sql(QStringLiteral("PRAGMA user_version = 28"));
        store.closeDatabase();
    }

    DataStore store;
    REQUIRE(store.initialize());
    CHECK(store.schemaVersion() == 29);
    CHECK(count(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name = 'trashed_pages'")) == 1);
    CHECK(count(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type = 'trigger' AND name = 'delete_page_history'")) == 0);
    CHECK(hasPage(store, QStringLiteral("old-page")));
    CHECK(store.getPageContentMarkdown(QStringLiteral("old-page")) == QStringLiteral("second"));
    CHECK(history(store, QStringLiteral("old-page")).size() == 2);
    CHECK(store.trashedPages().isEmpty());

    // Deleting after the upgrade keeps history: the trigger no longer erases it.
    store.deletePage(QStringLiteral("old-page"));
    CHECK(count(QStringLiteral("SELECT COUNT(*) FROM page_history_entries WHERE page_id = 'old-page'")) > 0);
}

TEST_CASE("Page trash: a trashed page keeps its history and purging removes it", "[qml][datastore][page-trash]") {
    RestoreHistoryDefault historyDefault;
    IsolatedDb isolated;
    isolated.use();
    DataStore store;
    REQUIRE(store.initialize());
    clearSeededPages();
    REQUIRE(store.setProperty("pageHistoryDefaultDays", 7));
    seedTree(store);
    capture(store);
    store.savePageContentMarkdown(QStringLiteral("child"), QStringLiteral("Child body, edited"));
    capture(store);
    const int childEntries = count(QStringLiteral("SELECT COUNT(*) FROM page_history_entries WHERE page_id = 'child'"));
    REQUIRE(childEntries > 0);
    REQUIRE(store.setProperty("pageHistoryDefaultDays", 30)); // a settings change re-prunes history

    store.deletePage(QStringLiteral("parent"));
    capture(store); // history capture must not touch trashed pages
    CHECK(count(QStringLiteral("SELECT COUNT(*) FROM page_history_entries WHERE page_id = 'child'")) == childEntries);
    CHECK(count(QStringLiteral("SELECT COUNT(*) FROM page_history_state WHERE page_id = 'child'")) == 1);

    REQUIRE(store.purgeTrashedPage(QStringLiteral("parent")));
    for (const auto* table : {"page_history_entries", "page_history_state", "page_history_settings"}) {
        CHECK(count(QStringLiteral("SELECT COUNT(*) FROM %1 WHERE page_id IN ('parent', 'child', 'grandchild')")
                        .arg(QLatin1String(table))) == 0);
    }
    CHECK(count(QStringLiteral("SELECT COUNT(*) FROM trashed_pages")) == 0);
    CHECK(store.trashedPages().isEmpty());
}

// ---------------------------------------------------------------- Phase 2: delete, restore, purge

TEST_CASE("Page trash: deleting a page moves it and its child pages to Trash as one item",
          "[qml][datastore][page-trash]") {
    IsolatedDb isolated;
    isolated.use();
    DataStore store;
    REQUIRE(store.initialize());
    clearSeededPages();
    const auto nb = seedTree(store);
    QSignalSpy pagesChanged(&store, &DataStore::pagesChanged);

    store.deletePage(QStringLiteral("parent"));

    CHECK(pagesChanged.count() >= 1);
    for (const auto* id : {"parent", "child", "grandchild"}) {
        INFO(id);
        CHECK_FALSE(hasPage(store, QString::fromLatin1(id)));
        CHECK(deletionRecorded(store, QString::fromLatin1(id)));
    }
    CHECK(hasPage(store, QStringLiteral("sibling")));

    const auto items = store.trashedPages();
    REQUIRE(items.size() == 1);
    const auto item = items.first().toMap();
    CHECK(item.value("pageId").toString() == QStringLiteral("parent"));
    CHECK(item.value("title").toString() == QStringLiteral("Parent"));
    CHECK(item.value("notebookId").toString() == nb);
    CHECK(item.value("pageCount").toInt() == 3);
    CHECK_FALSE(item.value("trashedAt").toString().isEmpty());
    CHECK(count(QStringLiteral("SELECT COUNT(*) FROM trashed_pages WHERE content_markdown = 'Grandchild body'")) == 1);
    CHECK(count(QStringLiteral("SELECT COUNT(*) FROM pending_page_sync WHERE page_id IN ('parent','child','grandchild')")) == 0);
}

TEST_CASE("Page trash: removing pages from the tree list trashes each removed subtree as one item",
          "[qml][datastore][page-trash]") {
    IsolatedDb isolated;
    isolated.use();
    DataStore store;
    REQUIRE(store.initialize());
    clearSeededPages();
    const auto nb = seedTree(store);

    // The page tree deletes by saving the list without the removed rows; child rows come first here.
    store.saveAllPages({treePage("sibling", "Sibling", nb, "", 0, 9)});

    const auto items = store.trashedPages();
    REQUIRE(items.size() == 1);
    CHECK(items.first().toMap().value("pageId").toString() == QStringLiteral("parent"));
    CHECK(items.first().toMap().value("pageCount").toInt() == 3);

    // A child deleted on its own earlier stays its own item when its parent follows it.
    store.restoreTrashedPage(QStringLiteral("parent"));
    store.deletePage(QStringLiteral("grandchild"));
    store.deletePage(QStringLiteral("parent"));
    const auto later = store.trashedPages();
    REQUIRE(later.size() == 2);
    CHECK(trashItem(store, QStringLiteral("grandchild")).value("pageCount").toInt() == 1);
    CHECK(trashItem(store, QStringLiteral("parent")).value("pageCount").toInt() == 2);
}

TEST_CASE("Page trash: replacing a notebook's page list trashes removed pages", "[qml][datastore][page-trash]") {
    IsolatedDb isolated;
    isolated.use();
    DataStore store;
    REQUIRE(store.initialize());
    clearSeededPages();
    const auto nb = seedTree(store);

    store.savePagesForNotebook(nb, {treePage("parent", "Parent", nb, "", 0, 5)});
    CHECK(trashItem(store, QStringLiteral("child")).value("pageCount").toInt() == 2);
    CHECK(trashItem(store, QStringLiteral("sibling")).value("pageCount").toInt() == 1);

    store.savePagesForNotebook(nb, {});
    CHECK(trashItem(store, QStringLiteral("parent")).value("pageCount").toInt() == 1);
    CHECK(store.getPagesForNotebook(nb).isEmpty());
}

TEST_CASE("Page trash: deleting a notebook with its pages moves the pages to Trash", "[qml][datastore][page-trash]") {
    IsolatedDb isolated;
    isolated.use();
    DataStore store;
    REQUIRE(store.initialize());
    clearSeededPages();
    const auto nb = seedTree(store);

    store.deleteNotebook(nb, true);

    CHECK(store.getPagesForNotebook(nb).isEmpty());
    CHECK(trashItem(store, QStringLiteral("parent")).value("pageCount").toInt() == 3);
    CHECK(trashItem(store, QStringLiteral("sibling")).value("pageCount").toInt() == 1);
    CHECK(deletionRecorded(store, QStringLiteral("grandchild")));

    // The notebook is gone, so a restored page becomes a loose note at the top.
    REQUIRE(store.restoreTrashedPage(QStringLiteral("parent")));
    const auto parent = pageById(store.getAllPages(), QStringLiteral("parent"));
    CHECK(parent.value("notebookId").toString().isEmpty());
    CHECK(parent.value("parentId").toString().isEmpty());
    CHECK(pageById(store.getAllPages(), QStringLiteral("grandchild")).value("parentId").toString() == QStringLiteral("child"));
}

TEST_CASE("Page trash: restore puts the item back under its parent with a new updated_at",
          "[qml][datastore][page-trash]") {
    RestoreHistoryDefault historyDefault;
    IsolatedDb isolated;
    isolated.use();
    DataStore store;
    REQUIRE(store.initialize());
    clearSeededPages();
    REQUIRE(store.setProperty("pageHistoryDefaultDays", 7));
    const auto nb = seedTree(store);
    capture(store);
    store.savePageContentMarkdown(QStringLiteral("child"), QStringLiteral("Child body, edited"));
    capture(store);
    const auto historyBefore = history(store, QStringLiteral("child")).size();
    REQUIRE(historyBefore > 0);
    const auto before = pageById(store.getAllPages(), QStringLiteral("child"));

    store.deletePage(QStringLiteral("child"));
    const auto deletedAt = pageById(store.getDeletedPagesForSync(), QStringLiteral("child")).value("deletedAt").toString();
    REQUIRE_FALSE(deletedAt.isEmpty());
    store.markPendingPagesSynced(store.getPendingPagesForSync());

    REQUIRE(store.restoreTrashedPage(QStringLiteral("child")));

    CHECK(store.trashedPages().isEmpty());
    for (const auto* id : {"child", "grandchild"}) {
        INFO(id);
        const auto page = pageById(store.getAllPages(), QString::fromLatin1(id));
        REQUIRE_FALSE(page.isEmpty());
        CHECK(page.value("updatedAt").toString() > deletedAt);
        CHECK(page.value("notebookId").toString() == nb);
        CHECK_FALSE(deletionRecorded(store, QString::fromLatin1(id)));
    }
    const auto child = pageById(store.getAllPages(), QStringLiteral("child"));
    CHECK(child.value("parentId").toString() == QStringLiteral("parent"));
    CHECK(child.value("depth").toInt() == 1);
    CHECK(child.value("sortOrder").toInt() == before.value("sortOrder").toInt());
    CHECK(pageById(store.getAllPages(), QStringLiteral("grandchild")).value("depth").toInt() == 2);
    CHECK(store.getPageContentMarkdown(QStringLiteral("child")) == QStringLiteral("Child body, edited"));
    CHECK(history(store, QStringLiteral("child")).size() == historyBefore);

    // The restore syncs as full pages, so a peer that purged the page receives all of it.
    const auto pending = store.getPendingPagesForSync();
    for (const auto* id : {"child", "grandchild"}) {
        INFO(id);
        const auto page = pageById(pending, QString::fromLatin1(id));
        REQUIRE_FALSE(page.isEmpty());
        CHECK(page.contains(QStringLiteral("contentMarkdown")));
        CHECK_FALSE(page.contains(QStringLiteral("contentPatch")));
    }
    CHECK(pageById(pending, QStringLiteral("child")).value("contentMarkdown").toString() == QStringLiteral("Child body, edited"));
}

TEST_CASE("Page trash: restore falls back to the top of the notebook when the parent is gone",
          "[qml][datastore][page-trash]") {
    IsolatedDb isolated;
    isolated.use();
    DataStore store;
    REQUIRE(store.initialize());
    clearSeededPages();
    const auto nb = seedTree(store);

    store.deletePage(QStringLiteral("child"));
    store.deletePage(QStringLiteral("parent"));
    REQUIRE(store.restoreTrashedPage(QStringLiteral("child")));

    const auto pages = store.getAllPages();
    const auto child = pageById(pages, QStringLiteral("child"));
    CHECK(child.value("notebookId").toString() == nb);
    CHECK(child.value("parentId").toString().isEmpty());
    CHECK(child.value("depth").toInt() == 0);
    const auto grandchild = pageById(pages, QStringLiteral("grandchild"));
    CHECK(grandchild.value("parentId").toString() == QStringLiteral("child"));
    CHECK(grandchild.value("depth").toInt() == 1);
    const auto sibling = pageById(pages, QStringLiteral("sibling"));
    CHECK(child.value("sortOrder").toInt() < sibling.value("sortOrder").toInt());

    // The parent stays in Trash on its own and can be restored too. It was a top page of its
    // notebook, so it returns to its old place there rather than to the top.
    CHECK(trashItem(store, QStringLiteral("parent")).value("pageCount").toInt() == 1);
    REQUIRE(store.restoreTrashedPage(QStringLiteral("parent")));
    const auto parent = pageById(store.getAllPages(), QStringLiteral("parent"));
    CHECK(parent.value("notebookId").toString() == nb);
    CHECK(parent.value("sortOrder").toInt() == 5);
    CHECK(parent.value("depth").toInt() == 0);
}

TEST_CASE("Page trash: delete permanently removes only this device's copy", "[qml][datastore][page-trash]") {
    IsolatedDb isolated;
    isolated.use();
    DataStore store;
    REQUIRE(store.initialize());
    clearSeededPages();
    seedTree(store);
    store.deletePage(QStringLiteral("parent"));
    const auto recordsBefore = store.getDeletedPagesForSync();

    CHECK_FALSE(store.purgeTrashedPage(QStringLiteral("child"))); // not an item root
    REQUIRE(store.purgeTrashedPage(QStringLiteral("parent")));

    CHECK(store.trashedPages().isEmpty());
    CHECK_FALSE(store.restoreTrashedPage(QStringLiteral("parent")));
    CHECK(store.getDeletedPagesForSync() == recordsBefore);
    CHECK(count(QStringLiteral("SELECT COUNT(*) FROM pending_page_sync WHERE page_id IN ('parent','child','grandchild')")) == 0);
}

TEST_CASE("Page trash: retention counts from when the page entered this device's trash",
          "[qml][datastore][page-trash]") {
    RestoreTrashRetention retention;
    IsolatedDb isolated;
    isolated.use();
    DataStore store;
    REQUIRE(store.initialize());
    clearSeededPages();
    seedTree(store);
    store.deletePage(QStringLiteral("parent"));
    store.deletePage(QStringLiteral("sibling"));
    const auto now = QDateTime::currentDateTimeUtc();
    sql(QStringLiteral("UPDATE trashed_pages SET trashed_at = ? WHERE trash_root_id = 'parent'"),
        {now.addDays(-8).toString("yyyy-MM-dd HH:mm:ss.zzz")});
    sql(QStringLiteral("UPDATE trashed_pages SET trashed_at = ? WHERE trash_root_id = 'sibling'"),
        {now.addDays(-6).toString("yyyy-MM-dd HH:mm:ss.zzz")});

    // An incoming deletion made long ago still starts its retention period now.
    store.applyPageUpdates({QVariantMap{{"pageId", "remote"}, {"title", "Remote"}, {"parentId", ""},
                                        {"updatedAt", now.addDays(-40).toString("yyyy-MM-dd HH:mm:ss.zzz")}}});
    store.applyDeletedPageUpdates({QVariantMap{{"pageId", "remote"},
                                               {"deletedAt", now.addDays(-30).toString("yyyy-MM-dd HH:mm:ss.zzz")}}});
    REQUIRE_FALSE(trashItem(store, QStringLiteral("remote")).isEmpty());

    SECTION("keep forever (0) keeps everything") {
        store.setTrashRetentionDays(0);
        store.purgeExpiredTrashedPages(now.addDays(365));
        CHECK(store.trashedPages().size() == 3);
    }
    SECTION("7 days purges only items trashed more than 7 days ago") {
        store.setTrashRetentionDays(7);
        store.purgeExpiredTrashedPages(now);
        CHECK(trashItem(store, QStringLiteral("parent")).isEmpty());
        CHECK(count(QStringLiteral("SELECT COUNT(*) FROM trashed_pages WHERE id IN ('child', 'grandchild')")) == 0);
        CHECK_FALSE(trashItem(store, QStringLiteral("sibling")).isEmpty());
        CHECK_FALSE(trashItem(store, QStringLiteral("remote")).isEmpty());
        CHECK(deletionRecorded(store, QStringLiteral("parent")));
    }
    SECTION("the purge runs when the database opens") {
        store.setTrashRetentionDays(7);
        store.closeDatabase();
        REQUIRE(store.initialize());
        CHECK(trashItem(store, QStringLiteral("parent")).isEmpty());
        CHECK_FALSE(trashItem(store, QStringLiteral("sibling")).isEmpty());
    }
}

TEST_CASE("Page trash: deletion records are kept beyond the old 100-record limit", "[qml][datastore][page-trash]") {
    IsolatedDb isolated;
    isolated.use();
    QSettings().setValue("sync/deleted_pages_retention", 2); // an old limit left in settings is ignored
    DataStore store;
    REQUIRE(store.initialize());
    clearSeededPages();
    QVariantList pages;
    for (int i = 0; i < 130; ++i) pages.append(treePage(QStringLiteral("bulk-%1").arg(i), "Bulk", "", "", 0, i));
    store.saveAllPages(pages);
    for (int i = 0; i < 130; ++i) store.deletePage(QStringLiteral("bulk-%1").arg(i));
    CHECK(store.getDeletedPagesForSync().size() == 130);
    store.closeDatabase();
    REQUIRE(store.initialize());
    CHECK(store.getDeletedPagesForSync().size() == 130);
    QSettings().remove("sync/deleted_pages_retention");
}

// ---------------------------------------------------------------- Phase 3: trashed pages stay hidden

namespace {

bool listsPage(const QVariantList& pages, const QString& id) { return !pageById(pages, id).isEmpty(); }

QString exportedText(const QString& folder) {
    QString text;
    QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        QFile file(it.next());
        if (file.open(QIODevice::ReadOnly)) text += it.fileName() + '\n' + QString::fromUtf8(file.readAll()) + '\n';
    }
    return text;
}

} // namespace

TEST_CASE("Page trash: trashed pages are hidden from every page reader", "[qml][datastore][page-trash]") {
    RestoreHistoryDefault historyDefault;
    IsolatedDb isolated;
    isolated.use();
    DataStore store;
    REQUIRE(store.initialize());
    clearSeededPages();
    REQUIRE(store.setProperty("pageHistoryDefaultDays", 7));
    const auto nb = seedTree(store);
    store.savePageContentMarkdown(QStringLiteral("child"), QStringLiteral("zebra notes [[Sibling]]"));
    store.savePageContentMarkdown(QStringLiteral("sibling"), QStringLiteral("links to zinc://page/child"));
    store.setPageShareAccess(QStringLiteral("child"), QStringLiteral("contact-1"), QStringLiteral("view"));
    sql(QStringLiteral("INSERT INTO page_conflicts (page_id, local_title, remote_title) VALUES ('child', 'Child', 'Child')"));
    store.setLastViewedPageId(QStringLiteral("child"));
    store.setStartupFixedPageId(QStringLiteral("child"));
    capture(store);

    store.deletePage(QStringLiteral("parent"));

    const QStringList trashed{QStringLiteral("parent"), QStringLiteral("child"), QStringLiteral("grandchild")};
    for (const auto& id : trashed) {
        INFO(id.toStdString());
        CHECK_FALSE(listsPage(store.getAllPages(), id));
        CHECK_FALSE(listsPage(store.getPagesForNotebook(nb), id));
        CHECK(store.getPage(id).isEmpty());
        CHECK(store.getPageContentMarkdown(id).isEmpty());
        CHECK_FALSE(store.pageTitles().contains(id));
        CHECK(store.resolvePageLink(id).value("status").toString() == QStringLiteral("notShared"));
        // Sync snapshots and manifests
        CHECK_FALSE(listsPage(store.getPagesForSync(), id));
        CHECK_FALSE(listsPage(store.getPagesForSyncSince(QStringLiteral("2000-01-01 00:00:00.000"), QString()), id));
        CHECK_FALSE(listsPage(store.getPendingPagesForSync(), id));
        CHECK_FALSE(listsPage(store.getPageManifest(), id));
        CHECK_FALSE(listsPage(store.getPagesForSyncFiltered({}), id));
        CHECK_FALSE(listsPage(store.getSharePagesForContact(QStringLiteral("contact-1")), id));
        CHECK_FALSE(listsPage(store.getPageConflicts(), id));
    }
    CHECK(store.searchPages(QStringLiteral("zebra")).isEmpty());
    CHECK(store.searchPages(QStringLiteral("Grandchild")).isEmpty());
    for (const auto& grant : store.getOutgoingShareGrants()) {
        CHECK(grant.toMap().value("id").toString() != QStringLiteral("child"));
    }

    // Startup page: neither the last viewed nor the fixed page can open a trashed page.
    for (int mode : {0, 1}) {
        store.setStartupPageMode(mode);
        CHECK_FALSE(trashed.contains(store.resolveStartupPageId(store.getAllPages())));
    }

    // Exports
    QTemporaryDir out;
    REQUIRE(store.exportNotebooks({nb}, QUrl::fromLocalFile(out.path()), QStringLiteral("markdown")));
    const auto exported = exportedText(out.path());
    CHECK(exported.contains(QStringLiteral("Sibling")));
    CHECK_FALSE(exported.contains(QStringLiteral("zebra")));
    CHECK_FALSE(exported.contains(QStringLiteral("Grandchild")));

    // History capture: nothing new is recorded for trashed pages.
    const int entries = count(QStringLiteral("SELECT COUNT(*) FROM page_history_entries"));
    capture(store);
    CHECK(count(QStringLiteral("SELECT COUNT(*) FROM page_history_entries")) == entries);

    // A late save from an editor still open on the page keeps the text in the trashed copy and
    // does not bring the page back.
    CHECK(store.savePageContentMarkdown(QStringLiteral("child"), QStringLiteral("late autosave")));
    store.savePage(QVariantMap{{"pageId", "grandchild"}, {"title", "Renamed late"}, {"contentMarkdown", "late"}});
    CHECK_FALSE(listsPage(store.getAllPages(), QStringLiteral("child")));
    CHECK_FALSE(listsPage(store.getAllPages(), QStringLiteral("grandchild")));
    CHECK(scalar(QStringLiteral("SELECT content_markdown FROM trashed_pages WHERE id = 'child'")).toString()
          == QStringLiteral("late autosave"));
    CHECK(store.trashedPages().size() == 1);

    // Restoring brings back the page together with its conflict.
    REQUIRE(store.restoreTrashedPage(QStringLiteral("parent")));
    CHECK(listsPage(store.getPageConflicts(), QStringLiteral("child")));
    CHECK(store.getPageContentMarkdown(QStringLiteral("child")) == QStringLiteral("late autosave"));
}

TEST_CASE("Page trash: share updates do not bring back a trashed shared mirror", "[qml][datastore][page-trash][share]") {
    IsolatedDb isolated;
    isolated.use();
    DataStore store;
    REQUIRE(store.initialize());
    clearSeededPages();
    const auto source = store.createPage(QStringLiteral("Shared plan"), QString(), QString(), 0, 0);
    store.savePageContentMarkdown(source, QStringLiteral("Owner content"));
    store.setPageShareAccess(source, QStringLiteral("contact-alice"), QStringLiteral("view"));
    const auto outgoing = store.getSharePagesForContact(QStringLiteral("contact-alice"));
    store.applyIncomingSharedPages(QStringLiteral("contact-bob"), outgoing);
    QString mirror;
    for (const auto& entry : store.getAllPages()) {
        const auto page = entry.toMap();
        if (page.value("sourcePageId").toString() == source && page.value("pageId").toString() != source)
            mirror = page.value("pageId").toString();
    }
    REQUIRE_FALSE(mirror.isEmpty());

    store.deletePage(mirror);
    store.applyIncomingSharedPages(QStringLiteral("contact-bob"), outgoing);

    CHECK_FALSE(hasPage(store, mirror));
    CHECK_FALSE(trashItem(store, mirror).isEmpty());
    REQUIRE(store.restoreTrashedPage(mirror));
    CHECK(hasPage(store, mirror));
}

// ---------------------------------------------------------------- Phase 4: sync

namespace {

// Devices are separate database files; like the other sync tests, one store is open at a time
// and snapshots are carried between them as the sync code would deliver them.
struct Snapshot {
    QVariantList pages;
    QVariantList deleted;
};

struct Device {
    const IsolatedDb& db;
    QString file;
    QString name;

    template <typename Fn> auto with(Fn&& fn) const {
        db.use(file);
        DataStore store;
        REQUIRE(store.initialize());
        return fn(store);
    }
    // Starts empty; the marker keeps the next open from seeding the default pages again.
    void create() const {
        with([](DataStore&) {
            clearSeededPages();
            sql(QStringLiteral("INSERT INTO deleted_notebooks (notebook_id, deleted_at) VALUES ('test-marker', '2000-01-01 00:00:00.000')"));
        });
    }
};

QVariantList fromDevice(QVariantList entries, const QString& deviceName) {
    for (auto& entry : entries) {
        auto map = entry.toMap();
        map.insert(QStringLiteral("remoteDeviceName"), deviceName); // added by SyncController on receipt
        entry = map;
    }
    return entries;
}

Snapshot fullSnapshot(DataStore& store) { return {store.getPagesForSync(), store.getDeletedPagesForSync()}; }
Snapshot pendingSnapshot(DataStore& store) { return {store.getPendingPagesForSync(), store.getDeletedPagesForSync()}; }

// The order SyncInboundCoordinator applies a snapshot in: pages, then deletion records.
void receive(DataStore& store, const Snapshot& snapshot, const QString& from) {
    store.applyPageUpdates(fromDevice(snapshot.pages, from));
    store.applyDeletedPageUpdates(fromDevice(snapshot.deleted, from));
}

void send(const Device& from, const Device& to, Snapshot (*read)(DataStore&) = fullSnapshot) {
    const auto snapshot = from.with([read](DataStore& store) { return read(store); });
    to.with([&](DataStore& store) { receive(store, snapshot, from.name); });
}

// What releases before page trash did with an incoming deletion record: erase the page.
void legacyApplyDeletedPages(const QVariantList& records) {
    for (const auto& entry : records) {
        const auto record = entry.toMap();
        sql(QStringLiteral("DELETE FROM pages WHERE id = ?"), {record.value("pageId")});
        sql(QStringLiteral("INSERT OR REPLACE INTO deleted_pages (page_id, deleted_at) VALUES (?, ?)"),
            {record.value("pageId"), record.value("deletedAt")});
    }
}

QString stamp(const QDateTime& time) { return time.toUTC().toString("yyyy-MM-dd HH:mm:ss.zzz"); }

} // namespace

TEST_CASE("Page trash: an incoming deletion moves the page and its child pages to Trash",
          "[qml][datastore][page-trash][sync]") {
    IsolatedDb isolated;
    const Device laptop{isolated, "laptop.db", "Laptop"};
    const Device phone{isolated, "phone.db", "Phone"};
    laptop.create();
    phone.create();
    laptop.with([](DataStore& store) { seedTree(store); });
    send(laptop, phone);
    laptop.with([](DataStore& store) { store.deletePage(QStringLiteral("parent")); });

    const auto snapshot = laptop.with([](DataStore& store) { return fullSnapshot(store); });
    phone.with([&](DataStore& store) {
        QSignalSpy notices(&store, &DataStore::pagesMovedToTrashBySync);
        receive(store, snapshot, laptop.name);
        for (const auto* id : {"parent", "child", "grandchild"}) CHECK_FALSE(hasPage(store, QString::fromLatin1(id)));
        CHECK(hasPage(store, QStringLiteral("sibling")));
        const auto item = trashItem(store, QStringLiteral("parent"));
        CHECK(item.value("pageCount").toInt() == 3);
        CHECK(store.trashedPages().size() == 1);
        CHECK(scalar(QStringLiteral("SELECT content_markdown FROM trashed_pages WHERE id = 'grandchild'")).toString()
              == QStringLiteral("Grandchild body"));
        REQUIRE(notices.count() == 1);
        CHECK(notices.first().at(0).toInt() == 3);
        CHECK(notices.first().at(1).toString() == QStringLiteral("Laptop"));

        // Peers re-send their records on every connection; that neither trashes nor announces again.
        receive(store, snapshot, laptop.name);
        CHECK(notices.count() == 1);
        CHECK(store.trashedPages().size() == 1);
    });
}

TEST_CASE("Page trash: an incoming deletion keeps the safeguards", "[qml][datastore][page-trash][sync]") {
    IsolatedDb isolated;
    isolated.use();
    DataStore store;
    REQUIRE(store.initialize());
    clearSeededPages();
    seedTree(store);
    QSignalSpy notices(&store, &DataStore::pagesMovedToTrashBySync);
    const auto deletedYesterday = stamp(QDateTime::currentDateTimeUtc().addDays(-1));

    SECTION("a local edit newer than the deletion wins") {
        store.savePageContentMarkdown(QStringLiteral("grandchild"), QStringLiteral("edited today"));
        sql(QStringLiteral("UPDATE pages SET updated_at = ? WHERE id <> 'grandchild'"),
            {stamp(QDateTime::currentDateTimeUtc().addDays(-2))});
        store.applyDeletedPageUpdates({QVariantMap{{"pageId", "parent"}, {"deletedAt", deletedYesterday}}});
        CHECK(hasPage(store, QStringLiteral("parent")));
        CHECK(hasPage(store, QStringLiteral("grandchild")));
    }
    SECTION("an unresolved conflict blocks the deletion") {
        sql(QStringLiteral("UPDATE pages SET updated_at = ?"), {stamp(QDateTime::currentDateTimeUtc().addDays(-2))});
        sql(QStringLiteral("INSERT INTO page_conflicts (page_id) VALUES ('child')"));
        store.applyDeletedPageUpdates({QVariantMap{{"pageId", "parent"}, {"deletedAt", deletedYesterday}}});
        CHECK(hasPage(store, QStringLiteral("child")));
    }
    CHECK(store.trashedPages().isEmpty());
    CHECK(notices.isEmpty());
}

TEST_CASE("Page trash: a restore reaches peers that hold the page in Trash and peers that purged it",
          "[qml][datastore][page-trash][sync]") {
    RestoreHistoryDefault historyDefault;
    IsolatedDb isolated;
    const Device desktop{isolated, "desktop.db", "Desktop"};
    const Device laptop{isolated, "laptop.db", "Laptop"};
    const Device phone{isolated, "phone.db", "Phone"};
    for (const auto* device : {&desktop, &laptop, &phone}) device->create();
    desktop.with([](DataStore& store) {
        seedTree(store);
        store.savePageContentMarkdown(QStringLiteral("child"), QStringLiteral("Child body, final"));
    });
    send(desktop, laptop);
    send(desktop, phone);
    const int laptopHistory = laptop.with([](DataStore& store) {
        REQUIRE(store.setProperty("pageHistoryDefaultDays", 7));
        capture(store);
        store.savePageContentMarkdown(QStringLiteral("child"), QStringLiteral("Child body, final"));
        capture(store);
        return count(QStringLiteral("SELECT COUNT(*) FROM page_history_state WHERE page_id = 'child'"));
    });
    REQUIRE(laptopHistory == 1);

    desktop.with([](DataStore& store) { store.deletePage(QStringLiteral("parent")); });
    send(desktop, laptop);
    send(desktop, phone);
    const auto oldRecords = desktop.with([](DataStore& store) { return store.getDeletedPagesForSync(); });
    laptop.with([](DataStore& store) { CHECK(trashItem(store, QStringLiteral("parent")).value("pageCount").toInt() == 3); });
    phone.with([](DataStore& store) { REQUIRE(store.purgeTrashedPage(QStringLiteral("parent"))); });

    desktop.with([](DataStore& store) { REQUIRE(store.restoreTrashedPage(QStringLiteral("parent"))); });
    // Incremental sync carries the restore as pending page changes.
    send(desktop, laptop, pendingSnapshot);
    send(desktop, phone, pendingSnapshot);

    const auto checkRestored = [](DataStore& store) {
        for (const auto* id : {"parent", "child", "grandchild"}) {
            INFO(id);
            CHECK(hasPage(store, QString::fromLatin1(id)));
        }
        CHECK(pageById(store.getAllPages(), QStringLiteral("grandchild")).value("parentId").toString() == QStringLiteral("child"));
        CHECK(store.getPageContentMarkdown(QStringLiteral("child")) == QStringLiteral("Child body, final"));
        CHECK(store.getPageContentMarkdown(QStringLiteral("grandchild")) == QStringLiteral("Grandchild body"));
        CHECK(store.trashedPages().isEmpty());
        CHECK(count(QStringLiteral("SELECT COUNT(*) FROM trashed_pages")) == 0);
    };
    laptop.with([&](DataStore& store) {
        checkRestored(store);
        // The page's history came back out of Trash with it.
        CHECK(count(QStringLiteral("SELECT COUNT(*) FROM page_history_state WHERE page_id = 'child'")) == 1);
    });
    phone.with(checkRestored);

    // A peer that has not seen the restore still sends the old deletion records; they lose.
    for (const auto* device : {&desktop, &laptop, &phone}) {
        device->with([&](DataStore& store) {
            QSignalSpy notices(&store, &DataStore::pagesMovedToTrashBySync);
            store.applyDeletedPageUpdates(fromDevice(oldRecords, QStringLiteral("Stale tablet")));
            checkRestored(store);
            CHECK(notices.isEmpty());
        });
    }

    // Full sync converges too: every device reports the same pages.
    const auto manifest = desktop.with([](DataStore& store) { return store.getPageManifest(); });
    for (const auto* device : {&laptop, &phone}) {
        device->with([&](DataStore& store) { CHECK(store.getPagesForSyncFiltered(manifest).isEmpty()); });
    }
}

TEST_CASE("Mixed versions: an older peer erases deleted pages, and a restore still brings them back to it",
          "[qml][datastore][page-trash][sync][mixed-version]") {
    IsolatedDb isolated;
    const Device updated{isolated, "updated.db", "Updated"};
    const Device older{isolated, "older.db", "Older"}; // its storage is driven the way older releases did
    updated.create();
    older.create();
    updated.with([](DataStore& store) { seedTree(store); });
    send(updated, older);

    updated.with([](DataStore& store) { store.deletePage(QStringLiteral("parent")); });
    const auto records = updated.with([](DataStore& store) { return store.getDeletedPagesForSync(); });
    // The deletion record format is unchanged: an id and a time, nothing an older peer would miss.
    REQUIRE(records.size() == 3);
    for (const auto& record : records) {
        CHECK(record.toMap().keys() == QStringList{QStringLiteral("deletedAt"), QStringLiteral("pageId")});
    }
    older.with([&](DataStore& store) {
        legacyApplyDeletedPages(records);
        CHECK_FALSE(hasPage(store, QStringLiteral("child")));
    });

    const auto restored = updated.with([](DataStore& store) {
        store.markPendingPagesSynced(store.getPendingPagesForSync()); // earlier edits were sent before
        REQUIRE(store.restoreTrashedPage(QStringLiteral("parent")));
        return store.getPendingPagesForSync();
    });
    const auto pageFields = updated.with([](DataStore& store) { return store.getPagesForSync().first().toMap().keys(); });
    REQUIRE(restored.size() == 3);
    for (const auto& entry : restored) {
        const auto page = entry.toMap();
        INFO(page.value("pageId").toString().toStdString());
        // An ordinary page update: full content, newer than the deletion, no new fields.
        CHECK(page.contains(QStringLiteral("contentMarkdown")));
        CHECK(page.value("updatedAt").toString() > pageById(records, page.value("pageId").toString()).value("deletedAt").toString());
        for (const auto& key : page.keys()) {
            const bool known = pageFields.contains(key)
                || QStringList{"baseUpdatedAt", "baseHash", "resultHash", "contentPatch"}.contains(key);
            CHECK(known);
        }
    }

    // Older releases apply a page newer than its deletion record as a new page (applyPageUpdates
    // keeps that rule unchanged), so the restore brings the page back on the older peer.
    older.with([&](DataStore& store) {
        store.applyPageUpdates(fromDevice(restored, QStringLiteral("Updated")));
        for (const auto* id : {"parent", "child", "grandchild"}) {
            INFO(id);
            CHECK(hasPage(store, QString::fromLatin1(id)));
            CHECK_FALSE(deletionRecorded(store, QString::fromLatin1(id)));
        }
        CHECK(store.getPageContentMarkdown(QStringLiteral("grandchild")) == QStringLiteral("Grandchild body"));
        CHECK(pageById(store.getAllPages(), QStringLiteral("child")).value("parentId").toString() == QStringLiteral("parent"));
    });

    // The older peer's stale records, sent before it saw the restore, do not trash the page again.
    updated.with([&](DataStore& store) {
        store.applyDeletedPageUpdates(fromDevice(records, QStringLiteral("Older")));
        CHECK(hasPage(store, QStringLiteral("parent")));
        CHECK(store.trashedPages().isEmpty());
    });

    // A deletion made on the older peer still moves the page to Trash here.
    older.with([](DataStore& store) {
        legacyApplyDeletedPages({QVariantMap{{"pageId", "sibling"}, {"deletedAt", stamp(QDateTime::currentDateTimeUtc().addSecs(5))}}});
        CHECK_FALSE(hasPage(store, QStringLiteral("sibling")));
    });
    send(older, updated);
    updated.with([](DataStore& store) {
        CHECK_FALSE(hasPage(store, QStringLiteral("sibling")));
        CHECK_FALSE(trashItem(store, QStringLiteral("sibling")).isEmpty());
    });
}
