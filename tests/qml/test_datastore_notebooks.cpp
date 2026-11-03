#include <catch2/catch_test_macros.hpp>

#include <QDate>

#include <QString>
#include <QSignalSpy>
#include <QVariantList>
#include <QVariantMap>

#include "ui/DataStore.hpp"

namespace {

QVariantMap makePage(const QString& pageId,
                     const QVariant& title,
                     const QString& updatedAt = QString(),
                     const QString& contentMarkdown = QString()) {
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
    return page;
}

QString notebookNameById(const QVariantList& notebooks, const QString& notebookId) {
    for (const auto& entry : notebooks) {
        const auto nb = entry.toMap();
        if (nb.value("notebookId").toString() == notebookId) {
            return nb.value("name").toString();
        }
    }
    return {};
}

} // namespace

TEST_CASE("DataStore: seedDefaultPages creates My Notebook and assigns pages", "[qml][datastore][notebooks]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto defaultNotebookId = store.defaultNotebookId();
    REQUIRE_FALSE(defaultNotebookId.isEmpty());

    const auto notebooks = store.getAllNotebooks();
    REQUIRE(notebookNameById(notebooks, defaultNotebookId) == QStringLiteral("My Notebook"));

    const auto pagesInDefault = store.getPagesForNotebook(defaultNotebookId);
    REQUIRE(pagesInDefault.size() >= 4);
    for (const auto& entry : pagesInDefault) {
        const auto page = entry.toMap();
        REQUIRE(page.value("notebookId").toString() == defaultNotebookId);
    }

    // "Loose notes" (empty notebookId) remain empty, not forced into the default notebook.
    QVariantMap loose = makePage("p_loose",
                                 QStringLiteral("Loose"),
                                 QStringLiteral("2026-01-01 00:00:00.000"),
                                 QStringLiteral("Body"));
    loose.insert("notebookId", QStringLiteral(""));
    QVariantList incoming;
    incoming.append(loose);
    store.applyPageUpdates(incoming);

    const auto looseRetrieved = store.getPage(QStringLiteral("p_loose"));
    REQUIRE(looseRetrieved.value("notebookId").toString() == QStringLiteral(""));
}

TEST_CASE("DataStore: applyPageUpdates defaults notebookId when absent", "[qml][datastore][notebooks]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto defaultNotebookId = store.defaultNotebookId();
    REQUIRE_FALSE(defaultNotebookId.isEmpty());

    QVariantList incoming;
    incoming.append(makePage("p_no_nb", QStringLiteral("Hello"), QStringLiteral("2026-01-01 00:00:00.000"), QStringLiteral("Body")));
    store.applyPageUpdates(incoming);

    const auto page = store.getPage(QStringLiteral("p_no_nb"));
    REQUIRE(page.value("notebookId").toString() == defaultNotebookId);
}

TEST_CASE("DataStore: applyPageUpdates keeps explicit empty notebookId", "[qml][datastore][notebooks]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QVariantMap page = makePage("p_empty_nb",
                                QStringLiteral("Loose"),
                                QStringLiteral("2026-01-01 00:00:00.000"),
                                QStringLiteral("Body"));
    page.insert("notebookId", QStringLiteral(""));
    QVariantList incoming;
    incoming.append(page);
    store.applyPageUpdates(incoming);

    const auto retrieved = store.getPage(QStringLiteral("p_empty_nb"));
    REQUIRE(retrieved.value("notebookId").toString() == QStringLiteral(""));
}

TEST_CASE("DataStore: can rename and delete the initial My Notebook", "[qml][datastore][notebooks]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto defaultNotebookId = store.defaultNotebookId();
    REQUIRE_FALSE(defaultNotebookId.isEmpty());

    store.renameNotebook(defaultNotebookId, QStringLiteral("Renamed"));
    {
        const auto notebooks = store.getAllNotebooks();
        REQUIRE(notebookNameById(notebooks, defaultNotebookId) == QStringLiteral("Renamed"));
    }

    store.deleteNotebook(defaultNotebookId);
    {
        const auto notebooks = store.getAllNotebooks();
        REQUIRE(notebookNameById(notebooks, defaultNotebookId).isEmpty());
    }

    QVariantList incoming;
    incoming.append(makePage("p_no_nb_after_delete",
                             QStringLiteral("Hello"),
                             QStringLiteral("2026-01-01 00:00:00.000"),
                             QStringLiteral("Body")));
    store.applyPageUpdates(incoming);

    const auto page = store.getPage(QStringLiteral("p_no_nb_after_delete"));
    REQUIRE(page.value("notebookId").toString() == QStringLiteral(""));
}

TEST_CASE("DataStore: deleteNotebook(deletePages=true) deletes pages and tombstones them", "[qml][datastore][notebooks]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto notebookId = store.createNotebook(QStringLiteral("Work"));
    REQUIRE_FALSE(notebookId.isEmpty());

    QVariantMap page1 = makePage(QStringLiteral("p_nb_1"),
                                 QStringLiteral("One"),
                                 QStringLiteral("2026-01-01 00:00:00.000"),
                                 QStringLiteral("Body"));
    page1.insert(QStringLiteral("notebookId"), notebookId);
    store.savePage(page1);

    QVariantMap page2 = makePage(QStringLiteral("p_nb_2"),
                                 QStringLiteral("Two"),
                                 QStringLiteral("2026-01-01 00:00:01.000"),
                                 QStringLiteral("Body"));
    page2.insert(QStringLiteral("notebookId"), notebookId);
    store.savePage(page2);

    REQUIRE(store.getPage(QStringLiteral("p_nb_1")).value("notebookId").toString() == notebookId);
    REQUIRE(store.getPage(QStringLiteral("p_nb_2")).value("notebookId").toString() == notebookId);

    store.deleteNotebook(notebookId, true);

    {
        const auto notebooks = store.getAllNotebooks();
        REQUIRE(notebookNameById(notebooks, notebookId).isEmpty());
    }

    REQUIRE(store.getPage(QStringLiteral("p_nb_1")).isEmpty());
    REQUIRE(store.getPage(QStringLiteral("p_nb_2")).isEmpty());

    const auto deleted = store.getDeletedPagesForSync();
    bool has1 = false;
    bool has2 = false;
    for (const auto& entry : deleted) {
        const auto m = entry.toMap();
        const auto id = m.value(QStringLiteral("pageId")).toString();
        if (id == QStringLiteral("p_nb_1")) has1 = true;
        if (id == QStringLiteral("p_nb_2")) has2 = true;
    }
    REQUIRE(has1);
    REQUIRE(has2);
}

TEST_CASE("DataStore: createPage inserts a page incrementally", "[qml][datastore][notebooks]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QSignalSpy pagesSpy(&store, &zinc::ui::DataStore::pagesChanged);

    const auto notebookId = store.createNotebook(QStringLiteral("Work"));
    REQUIRE_FALSE(notebookId.isEmpty());

    const auto pageId = store.createPage(QStringLiteral("API Created"),
                                         QStringLiteral(""),
                                         notebookId,
                                         1,
                                         42);
    REQUIRE_FALSE(pageId.isEmpty());

    const auto page = store.getPage(pageId);
    REQUIRE(page.value(QStringLiteral("pageId")).toString() == pageId);
    REQUIRE(page.value(QStringLiteral("title")).toString() == QStringLiteral("API Created"));
    REQUIRE(page.value(QStringLiteral("notebookId")).toString() == notebookId);
    REQUIRE(page.value(QStringLiteral("parentId")).toString().isEmpty());
    REQUIRE(page.value(QStringLiteral("depth")).toInt() == 1);
    REQUIRE(page.value(QStringLiteral("sortOrder")).toInt() == 42);

    REQUIRE(pagesSpy.count() == 1);
}

TEST_CASE("DataStore: createPage allows duplicate child titles under different parents and suffixes siblings",
          "[qml][datastore][notebooks][links]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto notebookId = store.createNotebook(QStringLiteral("Work"));
    REQUIRE_FALSE(notebookId.isEmpty());

    const auto parentA = store.createPage(QStringLiteral("Parent A"), QStringLiteral(""), notebookId, 1, 0);
    const auto parentB = store.createPage(QStringLiteral("Parent B"), QStringLiteral(""), notebookId, 1, 1);
    REQUIRE_FALSE(parentA.isEmpty());
    REQUIRE_FALSE(parentB.isEmpty());

    const auto childA1 = store.createPage(QStringLiteral("Child"), parentA, notebookId, 2, 2);
    const auto childB1 = store.createPage(QStringLiteral("Child"), parentB, notebookId, 2, 3);
    const auto childA2 = store.createPage(QStringLiteral("Child"), parentA, notebookId, 2, 4);
    REQUIRE_FALSE(childA1.isEmpty());
    REQUIRE_FALSE(childB1.isEmpty());
    REQUIRE_FALSE(childA2.isEmpty());

    REQUIRE(store.getPage(childA1).value(QStringLiteral("title")).toString() == QStringLiteral("Child"));
    REQUIRE(store.getPage(childB1).value(QStringLiteral("title")).toString() == QStringLiteral("Child"));
    REQUIRE(store.getPage(childA2).value(QStringLiteral("title")).toString() == QStringLiteral("Child (1)"));
}

TEST_CASE("DataStore: updatePageTreePlacements moves pages without deleting or clearing content",
          "[qml][datastore][notebooks][pagetree]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto notebookId = store.createNotebook(QStringLiteral("Work"));
    REQUIRE_FALSE(notebookId.isEmpty());

    const auto parentId = store.createPage(QStringLiteral("Parent"), QStringLiteral(""), notebookId, 1, 0);
    const auto movedId = store.createPage(QStringLiteral("Moved"), QStringLiteral(""), notebookId, 1, 1);
    const auto untouchedId = store.createPage(QStringLiteral("Untouched"), QStringLiteral(""), notebookId, 1, 2);
    REQUIRE_FALSE(parentId.isEmpty());
    REQUIRE_FALSE(movedId.isEmpty());
    REQUIRE_FALSE(untouchedId.isEmpty());

    QVariantMap moved = store.getPage(movedId);
    moved.insert(QStringLiteral("contentMarkdown"), QStringLiteral("keep me"));
    store.savePage(moved);

    QSignalSpy pagesSpy(&store, &zinc::ui::DataStore::pagesChanged);

    QVariantMap placement;
    placement.insert(QStringLiteral("pageId"), movedId);
    placement.insert(QStringLiteral("notebookId"), notebookId);
    placement.insert(QStringLiteral("parentId"), parentId);
    placement.insert(QStringLiteral("depth"), 2);
    placement.insert(QStringLiteral("sortOrder"), 42);
    QVariantList updates;
    updates.append(placement);

    store.updatePageTreePlacements(updates);

    const auto movedAfter = store.getPage(movedId);
    REQUIRE(movedAfter.value(QStringLiteral("parentId")).toString() == parentId);
    REQUIRE(movedAfter.value(QStringLiteral("notebookId")).toString() == notebookId);
    REQUIRE(movedAfter.value(QStringLiteral("depth")).toInt() == 2);
    REQUIRE(movedAfter.value(QStringLiteral("sortOrder")).toInt() == 42);
    REQUIRE(movedAfter.value(QStringLiteral("contentMarkdown")).toString() == QStringLiteral("keep me"));

    REQUIRE_FALSE(store.getPage(untouchedId).isEmpty());
    REQUIRE(pagesSpy.count() == 1);
}

TEST_CASE("DataStore: renamePage updates only the target page title", "[qml][datastore][notebooks]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto pageId = store.createPage(QStringLiteral("Before"),
                                         QStringLiteral(""),
                                         QStringLiteral(""),
                                         0,
                                         0);
    REQUIRE_FALSE(pageId.isEmpty());

    QSignalSpy pagesSpy(&store, &zinc::ui::DataStore::pagesChanged);

    store.renamePage(pageId, QStringLiteral("After"));

    const auto page = store.getPage(pageId);
    REQUIRE(page.value(QStringLiteral("title")).toString() == QStringLiteral("After"));
    REQUIRE(pagesSpy.count() == 1);

    pagesSpy.clear();
    store.renamePage(QStringLiteral("does_not_exist"), QStringLiteral("Ignored"));
    REQUIRE(pagesSpy.count() == 0);
}

TEST_CASE("DataStore: createPageFromTemplate clones markdown and blocks", "[qml][datastore][notebooks][template]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto notebookId = store.createNotebook(QStringLiteral("Templates"));
    REQUIRE_FALSE(notebookId.isEmpty());

    const auto templateId = store.createPage(QStringLiteral("Meeting Notes"),
                                             QStringLiteral(""),
                                             notebookId,
                                             1,
                                             0);
    REQUIRE_FALSE(templateId.isEmpty());

    store.setPageIcon(templateId, QStringLiteral("🧭"));
    store.savePageContentMarkdown(templateId, QStringLiteral("# Heading\n\nTemplate body"));

    QVariantList blocks;
    {
        QVariantMap heading;
        heading.insert(QStringLiteral("blockId"), QStringLiteral("block_heading"));
        heading.insert(QStringLiteral("blockType"), QStringLiteral("heading"));
        heading.insert(QStringLiteral("content"), QStringLiteral("Heading"));
        heading.insert(QStringLiteral("depth"), 0);
        heading.insert(QStringLiteral("checked"), false);
        heading.insert(QStringLiteral("collapsed"), false);
        heading.insert(QStringLiteral("language"), QStringLiteral(""));
        heading.insert(QStringLiteral("headingLevel"), 1);
        blocks.append(heading);
    }
    {
        QVariantMap paragraph;
        paragraph.insert(QStringLiteral("blockId"), QStringLiteral("block_paragraph"));
        paragraph.insert(QStringLiteral("blockType"), QStringLiteral("paragraph"));
        paragraph.insert(QStringLiteral("content"), QStringLiteral("Template body"));
        paragraph.insert(QStringLiteral("depth"), 0);
        paragraph.insert(QStringLiteral("checked"), false);
        paragraph.insert(QStringLiteral("collapsed"), false);
        paragraph.insert(QStringLiteral("language"), QStringLiteral(""));
        paragraph.insert(QStringLiteral("headingLevel"), 0);
        blocks.append(paragraph);
    }
    store.saveBlocksForPage(templateId, blocks);

    const auto clonedId = store.createPageFromTemplate(templateId,
                                                       QStringLiteral("Meeting Copy"),
                                                       templateId,
                                                       QStringLiteral(""),
                                                       1,
                                                       3);
    REQUIRE_FALSE(clonedId.isEmpty());
    REQUIRE(clonedId != templateId);

    const auto clonedPage = store.getPage(clonedId);
    REQUIRE(clonedPage.value(QStringLiteral("title")).toString() == QStringLiteral("Meeting Copy"));
    REQUIRE(clonedPage.value(QStringLiteral("parentId")).toString() == templateId);
    REQUIRE(clonedPage.value(QStringLiteral("notebookId")).toString() == notebookId);
    REQUIRE(clonedPage.value(QStringLiteral("icon")).toString() == QStringLiteral("🧭"));
    REQUIRE(clonedPage.value(QStringLiteral("depth")).toInt() == 1);
    REQUIRE(clonedPage.value(QStringLiteral("contentMarkdown")).toString() == QStringLiteral("# Heading\n\nTemplate body"));

    const auto clonedBlocks = store.getBlocksForPage(clonedId);
    REQUIRE(clonedBlocks.size() == 2);
    REQUIRE(clonedBlocks[0].toMap().value(QStringLiteral("content")).toString() == QStringLiteral("Heading"));
    REQUIRE(clonedBlocks[1].toMap().value(QStringLiteral("content")).toString() == QStringLiteral("Template body"));
    REQUIRE(clonedBlocks[0].toMap().value(QStringLiteral("blockId")).toString() != QStringLiteral("block_heading"));
    REQUIRE(clonedBlocks[1].toMap().value(QStringLiteral("blockId")).toString() != QStringLiteral("block_paragraph"));
}

TEST_CASE("DataStore: createPageFromTemplate expands macros only when instantiating", "[qml][datastore][notebooks][template][macros]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto templates = store.createNotebook(QStringLiteral("Templates"));
    const auto journal = store.createNotebook(QStringLiteral("Journal"));
    const auto parentId = store.createPage(QStringLiteral("Daily Logs"), QStringLiteral(""), journal, 1, 0);
    const auto templateId = store.createPage(QStringLiteral("Daily %yyyy-%mm-%dd"), QStringLiteral(""), templates, 1, 0);
    store.savePageContentMarkdown(templateId, QStringLiteral("# %title\nIn %parent / %notebook, 100%% sure"));
    QVariantMap paragraph;
    paragraph.insert(QStringLiteral("blockId"), QStringLiteral("block_paragraph"));
    paragraph.insert(QStringLiteral("blockType"), QStringLiteral("paragraph"));
    paragraph.insert(QStringLiteral("content"), QStringLiteral("Due %tomorrow"));
    store.saveBlocksForPage(templateId, {paragraph});

    const auto today = QDate::currentDate();
    const auto expectedTitle = QStringLiteral("Daily ") + today.toString(Qt::ISODate);
    const auto pageId = store.createPageFromTemplate(templateId, QString(), parentId, journal, 2, 0, true);
    REQUIRE_FALSE(pageId.isEmpty());
    const auto page = store.getPage(pageId);
    CHECK(page.value(QStringLiteral("title")).toString() == expectedTitle);
    CHECK(page.value(QStringLiteral("contentMarkdown")).toString()
          == QStringLiteral("# ") + expectedTitle + QStringLiteral("\nIn Daily Logs / Journal, 100% sure"));
    const auto blocks = store.getBlocksForPage(pageId);
    REQUIRE(blocks.size() == 1);
    CHECK(blocks[0].toMap().value(QStringLiteral("content")).toString()
          == QStringLiteral("Due ") + today.addDays(1).toString(Qt::ISODate));

    // Copying a template verbatim (e.g. "Create Template from Page") keeps the macros.
    const auto copyId = store.createPageFromTemplate(templateId, QString(), QString(), templates, 1, 1);
    CHECK(store.getPage(copyId).value(QStringLiteral("contentMarkdown")).toString()
          == QStringLiteral("# %title\nIn %parent / %notebook, 100%% sure"));
}

TEST_CASE("DataStore: tree copy preserves descendants and content with fresh identities", "[qml][datastore][tree-transfer]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    const auto sourceNotebook = store.createNotebook("Source");
    const auto targetNotebook = store.createNotebook("Target");
    const auto source = store.createPage("Parent", "", sourceNotebook, 1, 0);
    const auto child = store.createPage("Child", source, sourceNotebook, 2, 0);
    const auto grandchild = store.createPage("Grandchild", child, sourceNotebook, 3, 0);
    store.savePageContentMarkdown(child, "![image](attachment://retained)\nBody");
    store.setPageIcon(child, "⭐");
    const auto target = store.createPage("Destination", "", targetNotebook, 1, 0);

    const auto copied = store.transferTreeNode("page", source, "page", target, true);
    REQUIRE_FALSE(copied.isEmpty());
    REQUIRE(copied != source);
    REQUIRE(store.getPage(copied).value("parentId").toString() == target);
    const auto pages = store.getPagesForNotebook(targetNotebook);
    REQUIRE(pages.size() == 4);
    QString copiedChild;
    QString copiedGrandchild;
    for (const auto& entry : pages) {
        const auto page = entry.toMap();
        if (page.value("title") == "Child") copiedChild = page.value("pageId").toString();
        if (page.value("title") == "Grandchild") copiedGrandchild = page.value("pageId").toString();
    }
    REQUIRE_FALSE(copiedChild.isEmpty());
    REQUIRE(copiedChild != child);
    REQUIRE(copiedGrandchild != grandchild);
    REQUIRE(store.getPage(copiedChild).value("parentId").toString() == copied);
    REQUIRE(store.getPage(copiedGrandchild).value("parentId").toString() == copiedChild);
    REQUIRE(store.getPage(copiedGrandchild).value("depth").toInt() == 4);
    REQUIRE(store.getPage(copiedChild).value("icon").toString() == "⭐");
    REQUIRE(store.getPageContentMarkdown(copiedChild) == store.getPageContentMarkdown(child));
    REQUIRE(store.getPagesForNotebook(sourceNotebook).size() == 3);

    // Copying into a descendant uses a finite snapshot; moving there would create a cycle.
    REQUIRE(store.transferTreeNode("page", source, "page", grandchild, false).isEmpty());
    REQUIRE_FALSE(store.transferTreeNode("page", source, "page", grandchild, true).isEmpty());
}

TEST_CASE("DataStore: tree move preserves identities and rejects invalid destinations", "[qml][datastore][tree-transfer]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    const auto notebook = store.createNotebook("Source");
    const auto targetNotebook = store.createNotebook("Target");
    const auto source = store.createPage("Parent", "", notebook, 1, 0);
    const auto child = store.createPage("Child", source, notebook, 2, 0);
    store.savePageContentMarkdown(child, "Preserved");
    REQUIRE(store.transferTreeNode("page", source, "page", source, false).isEmpty());
    REQUIRE(store.transferTreeNode("page", source, "notebook", "missing", false).isEmpty());
    REQUIRE(store.transferTreeNode("page", source, "notebook", targetNotebook, false) == source);
    REQUIRE(store.getPage(source).value("parentId").toString().isEmpty());
    REQUIRE(store.getPage(child).value("notebookId").toString() == targetNotebook);
    REQUIRE(store.getPage(child).value("depth").toInt() == 2);
    REQUIRE(store.getPageContentMarkdown(child) == "Preserved");
    REQUIRE(store.getPage(child).value("parentId").toString() == source);
}

TEST_CASE("DataStore: notebook transfer keeps a named container and complete hierarchy", "[qml][datastore][tree-transfer]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    const auto sourceNotebook = store.createNotebook("Source");
    const auto targetNotebook = store.createNotebook("Target");
    const auto parent = store.createPage("Parent", "", sourceNotebook, 1, 0);
    const auto child = store.createPage("Child", parent, sourceNotebook, 2, 0);
    store.savePageContentMarkdown(child, "Notebook body");
    QSignalSpy pagesSpy(&store, &zinc::ui::DataStore::pagesChanged);
    REQUIRE(store.transferTreeNode("notebook", sourceNotebook, "page", child, false).isEmpty());
    REQUIRE(store.transferTreeNode("notebook", sourceNotebook, "notebook", sourceNotebook, false).isEmpty());
    REQUIRE(pagesSpy.count() == 0);
    const auto copy = store.transferTreeNode("notebook", sourceNotebook, "notebook", targetNotebook, true);
    REQUIRE_FALSE(copy.isEmpty());
    REQUIRE(store.getPage(copy).value("title").toString() == "Source");
    REQUIRE(store.getPagesForNotebook(targetNotebook).size() == 3);
    REQUIRE(store.getPagesForNotebook(sourceNotebook).size() == 2);
    REQUIRE(pagesSpy.count() == 1);

    const auto moved = store.transferTreeNode("notebook", sourceNotebook, "page", copy, false);
    REQUIRE_FALSE(moved.isEmpty());
    REQUIRE(store.getNotebook(sourceNotebook).isEmpty());
    REQUIRE(store.getPage(moved).value("parentId").toString() == copy);
    REQUIRE(store.getPage(parent).value("parentId").toString() == moved);
    REQUIRE(store.getPage(child).value("parentId").toString() == parent);
    REQUIRE(store.getPage(child).value("notebookId").toString() == targetNotebook);
    REQUIRE(store.getPageContentMarkdown(child) == "Notebook body");
    REQUIRE(pagesSpy.count() == 2);
    const auto emptyNotebook = store.createNotebook("Empty");
    REQUIRE_FALSE(store.transferTreeNode("notebook", emptyNotebook, "notebook", targetNotebook, true).isEmpty());
}

TEST_CASE("DataStore: tree destinations derive depth from hierarchy", "[qml][datastore][tree-transfer]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    // Seeded pages historically have depth zero even though they belong to a notebook.
    const auto copy = store.transferTreeNode("page", "default-personal", "page", "default-getting-started", true);
    REQUIRE_FALSE(copy.isEmpty());
    REQUIRE(store.getPage(copy).value("depth").toInt() == 2);
}

TEST_CASE("DataStore: re-applying unchanged notebooks emits no notebooksChanged", "[qml][datastore][notebooks][perf]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QVariantMap nb;
    nb.insert("notebookId", "nb-same");
    nb.insert("name", "Same");
    nb.insert("sortOrder", 3);
    nb.insert("updatedAt", "2026-01-11 00:00:00.000");
    const QVariantList notebooks{nb};

    QSignalSpy firstSpy(&store, &zinc::ui::DataStore::notebooksChanged);
    store.applyNotebookUpdates(notebooks);
    REQUIRE(firstSpy.count() == 1);
    REQUIRE(notebookNameById(store.getNotebooksForSync(), "nb-same") == QStringLiteral("Same"));

    QSignalSpy repeatSpy(&store, &zinc::ui::DataStore::notebooksChanged);
    store.applyNotebookUpdates(notebooks);
    REQUIRE(repeatSpy.count() == 0);
}

TEST_CASE("DataStore: re-applying the same deleted notebooks is a no-op", "[qml][datastore][notebooks][perf]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QVariantMap nb;
    nb.insert("notebookId", "nb-gone");
    nb.insert("name", "Gone");
    nb.insert("sortOrder", 1);
    nb.insert("updatedAt", "2026-01-11 00:00:00.000");
    store.applyNotebookUpdates(QVariantList{nb});

    QVariantMap deleted;
    deleted.insert("notebookId", "nb-gone");
    deleted.insert("deletedAt", "2026-01-11 00:00:20.000");
    QVariantMap deletedMissing;
    deletedMissing.insert("notebookId", "nb-never");
    deletedMissing.insert("deletedAt", "2026-01-11 00:00:20.000");
    const QVariantList deletedNotebooks{deleted, deletedMissing};

    QSignalSpy firstNotebooks(&store, &zinc::ui::DataStore::notebooksChanged);
    store.applyDeletedNotebookUpdates(deletedNotebooks);
    REQUIRE(firstNotebooks.count() == 1);
    REQUIRE(notebookNameById(store.getNotebooksForSync(), "nb-gone").isEmpty());
    QStringList recorded;
    for (const auto& entry : store.getDeletedNotebooksForSync()) {
        recorded.append(entry.toMap().value("notebookId").toString());
    }
    REQUIRE(recorded.contains(QStringLiteral("nb-gone")));
    REQUIRE(recorded.contains(QStringLiteral("nb-never")));

    QSignalSpy repeatNotebooks(&store, &zinc::ui::DataStore::notebooksChanged);
    QSignalSpy repeatPages(&store, &zinc::ui::DataStore::pagesChanged);
    store.applyDeletedNotebookUpdates(deletedNotebooks);
    REQUIRE(repeatNotebooks.count() == 0);
    REQUIRE(repeatPages.count() == 0);
}

TEST_CASE("DataStore: a subpage created without a notebook joins its parent's notebook and gets a unique title",
          "[qml][datastore][notebooks][template]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    const auto notebookId = store.createNotebook(QStringLiteral("My Notebook"));
    const auto templatesId = store.createNotebook(QStringLiteral("Templates"));
    const auto year = store.createPage(QStringLiteral("2026"), QString(), notebookId, 0, 0);
    REQUIRE_FALSE(store.createPage(QStringLiteral("2026 Week 44"), year, notebookId, 1, 0).isEmpty());

    SECTION("plain subpage") {
        const auto id = store.createPage(QStringLiteral("2026 Week 44"), year, QString(), 1, 1);
        const auto page = store.getPage(id);
        REQUIRE(page.value(QStringLiteral("notebookId")).toString() == notebookId);
        REQUIRE(page.value(QStringLiteral("title")).toString() == QStringLiteral("2026 Week 44 (1)"));
    }
    SECTION("subpage from a template") {
        const auto templateId = store.createPage(QStringLiteral("%yyyy Week 44"), QString(), templatesId, 0, 0);
        const auto id = store.createPageFromTemplate(templateId, QString(), year, QString(), 1, 1, true);
        const auto page = store.getPage(id);
        REQUIRE(page.value(QStringLiteral("notebookId")).toString() == notebookId);
        REQUIRE(page.value(QStringLiteral("title")).toString().endsWith(QStringLiteral("Week 44 (1)")));
    }
}
