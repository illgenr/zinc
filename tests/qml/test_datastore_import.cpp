#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUrl>

#include "ui/DataStore.hpp"

namespace {

QVariantMap makePage(const QString& pageId,
                     const QString& notebookId,
                     const QString& title,
                     const QString& contentMarkdown) {
    QVariantMap page;
    page.insert("pageId", pageId);
    page.insert("notebookId", notebookId);
    page.insert("title", title);
    page.insert("parentId", "");
    page.insert("depth", 0);
    page.insert("sortOrder", 0);
    page.insert("contentMarkdown", contentMarkdown);
    return page;
}

bool hasAnyNotebookNamed(const zinc::ui::DataStore& store, const QString& name) {
    const auto notebooks = const_cast<zinc::ui::DataStore&>(store).getAllNotebooks();
    for (const auto& v : notebooks) {
        const auto nb = v.toMap();
        if (nb.value(QStringLiteral("name")).toString() == name) {
            return true;
        }
    }
    return false;
}

QString notebookIdForName(const zinc::ui::DataStore& store, const QString& name) {
    const auto notebooks = const_cast<zinc::ui::DataStore&>(store).getAllNotebooks();
    for (const auto& v : notebooks) {
        const auto nb = v.toMap();
        if (nb.value(QStringLiteral("name")).toString() == name) {
            return nb.value(QStringLiteral("notebookId")).toString();
        }
    }
    return {};
}

bool hasPageId(const zinc::ui::DataStore& store, const QString& pageId) {
    const auto pages = const_cast<zinc::ui::DataStore&>(store).getAllPages();
    for (const auto& v : pages) {
        const auto p = v.toMap();
        if (p.value(QStringLiteral("pageId")).toString() == pageId) {
            return true;
        }
    }
    return false;
}

bool writeTextFile(const QString& path, const QString& text) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    return f.write(text.toUtf8()) == text.toUtf8().size();
}

QVariantMap findPageByTitleInNotebook(zinc::ui::DataStore& store,
                                      const QString& notebookId,
                                      const QString& title) {
    const auto pages = store.getPagesForNotebook(notebookId);
    for (const auto& v : pages) {
        const auto page = v.toMap();
        if (page.value(QStringLiteral("title")).toString() == title) return page;
    }
    return {};
}

} // namespace

TEST_CASE("DataStore: import notebooks from markdown export (backup/restore)", "[qml][datastore][import]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto nbId = store.createNotebook(QStringLiteral("Pics"));
    REQUIRE_FALSE(nbId.isEmpty());

    const auto onePxPng = QStringLiteral(
        "data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO5WZ4cAAAAASUVORK5CYII=");
    const auto attachmentId = store.saveAttachmentFromDataUrl(onePxPng);
    REQUIRE_FALSE(attachmentId.isEmpty());

    const auto pageId = QStringLiteral("00000000-0000-0000-0000-0000000000aa");
    const auto md = QStringLiteral("<img src=\"image://attachments/%1\" alt=\"\" title=\"t\">").arg(attachmentId);
    store.savePage(makePage(pageId, nbId, QStringLiteral("WithImage"), md));

    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const auto exportRoot = QUrl::fromLocalFile(tmp.path());
    REQUIRE(store.exportNotebooks(QVariantList{nbId}, exportRoot, QStringLiteral("markdown"), true));

    REQUIRE(store.resetDatabase());
    REQUIRE(store.importNotebooks(exportRoot, QStringLiteral("auto"), true));

    REQUIRE(hasAnyNotebookNamed(store, QStringLiteral("Pics")));
    REQUIRE(hasPageId(store, pageId));

    const auto importedMd = store.getPageContentMarkdown(pageId);
    REQUIRE(importedMd.contains(QStringLiteral("image://attachments/")));

    const auto attachments = store.getAttachmentsForSync();
    bool found = false;
    for (const auto& v : attachments) {
        const auto a = v.toMap();
        if (a.value(QStringLiteral("attachmentId")).toString() == attachmentId) {
            found = true;
            REQUIRE_FALSE(a.value(QStringLiteral("dataBase64")).toString().isEmpty());
        }
    }
    REQUIRE(found);
}

TEST_CASE("DataStore: importing without replaceExisting duplicates notebooks", "[qml][datastore][import]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    // Existing notebook
    const auto existingId = store.createNotebook(QStringLiteral("Work"));
    REQUIRE_FALSE(existingId.isEmpty());

    // Export-like folder (no manifest)
    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const auto root = QDir(tmp.path());
    REQUIRE(root.mkpath(QStringLiteral("Work")));
    const auto nbDir = QDir(root.filePath(QStringLiteral("Work")));
    {
        QFile f(nbDir.filePath(QStringLiteral("Note.md")));
        REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("# Hello\n\nBody\n");
    }

    REQUIRE(store.importNotebooks(QUrl::fromLocalFile(tmp.path()), QStringLiteral("markdown"), false));

    REQUIRE(hasAnyNotebookNamed(store, QStringLiteral("Work (2)")));
    const auto importedNbId = notebookIdForName(store, QStringLiteral("Work (2)"));
    REQUIRE_FALSE(importedNbId.isEmpty());

    const auto pages = store.getPagesForNotebook(importedNbId);
    REQUIRE(pages.size() == 1);
    const auto pageId = pages[0].toMap().value(QStringLiteral("pageId")).toString();
    REQUIRE_FALSE(pageId.isEmpty());
    REQUIRE(store.getPageContentMarkdown(pageId).contains(QStringLiteral("# Hello")));
}

TEST_CASE("DataStore: importing a manifest export without replaceExisting duplicates notebooks", "[qml][datastore][import]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto nbId = store.createNotebook(QStringLiteral("Pics"));
    REQUIRE_FALSE(nbId.isEmpty());

    const auto onePxPng = QStringLiteral(
        "data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO5WZ4cAAAAASUVORK5CYII=");
    const auto attachmentId = store.saveAttachmentFromDataUrl(onePxPng);
    REQUIRE_FALSE(attachmentId.isEmpty());

    const auto md = QStringLiteral("<img src=\"image://attachments/%1\" alt=\"\" title=\"t\">").arg(attachmentId);
    store.savePage(makePage(QStringLiteral("p_img"), nbId, QStringLiteral("WithImage"), md));

    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const auto exportRoot = QUrl::fromLocalFile(tmp.path());
    REQUIRE(store.exportNotebooks(QVariantList{nbId}, exportRoot, QStringLiteral("markdown"), true));

    // Import into existing DB without replace; should create a second notebook.
    REQUIRE(store.importNotebooks(exportRoot, QStringLiteral("auto"), false));
    REQUIRE(hasAnyNotebookNamed(store, QStringLiteral("Pics (2)")));

    const auto importedNbId = notebookIdForName(store, QStringLiteral("Pics (2)"));
    REQUIRE_FALSE(importedNbId.isEmpty());

    const auto pages = store.getPagesForNotebook(importedNbId);
    REQUIRE(pages.size() == 1);
    const auto pageId = pages[0].toMap().value(QStringLiteral("pageId")).toString();
    REQUIRE_FALSE(pageId.isEmpty());

    const auto importedMd = store.getPageContentMarkdown(pageId);
    REQUIRE(importedMd.contains(QStringLiteral("image://attachments/")));
}

TEST_CASE("DataStore: import Notion archive creates one notebook with hierarchy and rewritten links",
          "[qml][datastore][import][notion]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QDir root(tmp.path());
    const auto notionRoot = root.filePath(QStringLiteral("Export-sample"));
    REQUIRE(root.mkpath(QStringLiteral("Export-sample")));
    const QDir notionDir(notionRoot);

    REQUIRE(writeTextFile(
        notionDir.filePath(QStringLiteral("index.html")),
        QStringLiteral("<html><body><p>Workspace name: Test Notion Workspace</p></body></html>")));

    REQUIRE(writeTextFile(
        notionDir.filePath(QStringLiteral("Root Page 11111111111111111111111111111111.md")),
        QStringLiteral(
            "# Root\n"
            "[Child](Root%20Page/Child%20Page%2022222222222222222222222222222222.md)\n"
            "[Table](Root%20Table%2033333333333333333333333333333333.csv)\n"
            "![Img](Root%20Page/cover.png)\n")));

    REQUIRE(notionDir.mkpath(QStringLiteral("Root Page")));
    REQUIRE(writeTextFile(
        notionDir.filePath(QStringLiteral("Root Page/Child Page 22222222222222222222222222222222.md")),
        QStringLiteral("child body\n")));

    REQUIRE(writeTextFile(
        notionDir.filePath(QStringLiteral("Root Table 33333333333333333333333333333333.csv")),
        QStringLiteral("Name,Value\nA,1\nB,2\n")));

    const auto pngBytes = QByteArray::fromBase64(
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO5WZ4cAAAAASUVORK5CYII=");
    {
        QFile img(notionDir.filePath(QStringLiteral("Root Page/cover.png")));
        REQUIRE(img.open(QIODevice::WriteOnly));
        REQUIRE(img.write(pngBytes) == pngBytes.size());
    }

    REQUIRE(store.importNotebooks(QUrl::fromLocalFile(notionRoot), QStringLiteral("notion"), false));

    REQUIRE(hasAnyNotebookNamed(store, QStringLiteral("Test Notion Workspace")));
    const auto notebookId = notebookIdForName(store, QStringLiteral("Test Notion Workspace"));
    REQUIRE_FALSE(notebookId.isEmpty());

    const auto rootPage = findPageByTitleInNotebook(store, notebookId, QStringLiteral("Root Page"));
    const auto childPage = findPageByTitleInNotebook(store, notebookId, QStringLiteral("Child Page"));
    const auto tablePage = findPageByTitleInNotebook(store, notebookId, QStringLiteral("Root Table"));

    REQUIRE(!rootPage.isEmpty());
    REQUIRE(!childPage.isEmpty());
    REQUIRE(!tablePage.isEmpty());

    REQUIRE(childPage.value(QStringLiteral("parentId")).toString() ==
            rootPage.value(QStringLiteral("pageId")).toString());

    const auto rootMarkdown = store.getPageContentMarkdown(rootPage.value(QStringLiteral("pageId")).toString());
    REQUIRE(rootMarkdown.contains(
        QStringLiteral("zinc://page/") + childPage.value(QStringLiteral("pageId")).toString()));
    REQUIRE(rootMarkdown.contains(
        QStringLiteral("zinc://page/") + tablePage.value(QStringLiteral("pageId")).toString()));
    REQUIRE(rootMarkdown.contains(QStringLiteral("image://attachments/")));

    const auto tableMarkdown = store.getPageContentMarkdown(tablePage.value(QStringLiteral("pageId")).toString());
    REQUIRE(tableMarkdown.contains(QStringLiteral("| Name | Value |")));
    REQUIRE(tableMarkdown.contains(QStringLiteral("| --- | --- |")));
    REQUIRE(tableMarkdown.contains(QStringLiteral("| A | 1 |")));
}

TEST_CASE("DataStore: import Notion archive emits pagesChanged once",
          "[qml][datastore][import][notion][signals]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QDir root(tmp.path());
    const auto notionRoot = root.filePath(QStringLiteral("Export-signals"));
    REQUIRE(root.mkpath(QStringLiteral("Export-signals")));
    const QDir notionDir(notionRoot);

    REQUIRE(writeTextFile(
        notionDir.filePath(QStringLiteral("index.html")),
        QStringLiteral("<html><body><p>Workspace name: Signal Test Workspace</p></body></html>")));
    REQUIRE(writeTextFile(
        notionDir.filePath(QStringLiteral("Page A 11111111111111111111111111111111.md")),
        QStringLiteral("# A\n")));
    REQUIRE(writeTextFile(
        notionDir.filePath(QStringLiteral("Page B 22222222222222222222222222222222.md")),
        QStringLiteral("# B\n")));
    REQUIRE(writeTextFile(
        notionDir.filePath(QStringLiteral("Page C 33333333333333333333333333333333.md")),
        QStringLiteral("# C\n")));

    QSignalSpy pagesSpy(&store, &zinc::ui::DataStore::pagesChanged);
    REQUIRE(store.importNotebooks(QUrl::fromLocalFile(notionRoot), QStringLiteral("notion"), false));
    REQUIRE(pagesSpy.count() == 1);
}
