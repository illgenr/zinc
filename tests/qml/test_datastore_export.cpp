#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QUrl>

#include "ui/DataStore.hpp"

namespace {

QVariantMap makePage(const QString& pageId,
                     const QString& notebookId,
                     const QVariant& title,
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

QString readAllText(const QString& filePath) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(f.readAll());
}

QStringList listFilesRecursively(const QString& rootPath) {
    QStringList files;
    QDir root(rootPath);
    const auto entries = root.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot);
    for (const auto& info : entries) {
        if (info.isDir()) {
            for (const auto& child : listFilesRecursively(info.absoluteFilePath())) {
                files.append(child);
            }
        } else {
            files.append(info.absoluteFilePath());
        }
    }
    return files;
}

QStringList fileNamesOnly(const QStringList& paths) {
    QStringList names;
    names.reserve(paths.size());
    for (const auto& p : paths) {
        names.append(QFileInfo(p).fileName());
    }
    return names;
}

QStringList filterBySuffix(const QStringList& paths, const QString& suffix) {
    QStringList out;
    for (const auto& p : paths) {
        if (p.endsWith(suffix)) out.append(p);
    }
    return out;
}

} // namespace

TEST_CASE("DataStore: export notebooks as markdown", "[qml][datastore][export]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto workId = store.createNotebook(QStringLiteral("Work"));
    REQUIRE_FALSE(workId.isEmpty());

    store.savePage(makePage(QStringLiteral("p1"), workId, QStringLiteral("Meeting Notes"), QStringLiteral("# Meeting\n\nAgenda")));
    store.savePage(makePage(QStringLiteral("p2"), workId, QStringLiteral("Todo"), QStringLiteral("- A\n- B")));

    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());

    const QVariantList notebookIds{workId};
    const auto ok = store.exportNotebooks(notebookIds, QUrl::fromLocalFile(tmp.path()), QStringLiteral("markdown"), false);
    REQUIRE(ok);

    const auto files = listFilesRecursively(tmp.path());
    REQUIRE(files.size() == 3); // pages + manifest

    const auto mdFiles = filterBySuffix(files, QStringLiteral(".md"));
    REQUIRE(mdFiles.size() == 2);

    const auto names = fileNamesOnly(mdFiles);
    REQUIRE(names.contains(QStringLiteral("Meeting Notes.md")));
    REQUIRE(names.contains(QStringLiteral("Todo.md")));
    REQUIRE(readAllText(mdFiles[0]).size() > 0);
    REQUIRE(readAllText(mdFiles[1]).size() > 0);

    const auto allText = readAllText(mdFiles[0]) + "\n" + readAllText(mdFiles[1]);
    REQUIRE(allText.contains(QStringLiteral("# Meeting")));
    REQUIRE(allText.contains(QStringLiteral("- A")));
}

TEST_CASE("DataStore: export notebooks as html", "[qml][datastore][export]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto nbId = store.createNotebook(QStringLiteral("Personal"));
    REQUIRE_FALSE(nbId.isEmpty());

    store.savePage(makePage(QStringLiteral("p_html"),
                            nbId,
                            QStringLiteral("Hello"),
                            QStringLiteral("# Hello\n\n- [ ] Todo\n- [x] Done\n")));

    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());

    const auto ok = store.exportNotebooks(QVariantList{nbId}, QUrl::fromLocalFile(tmp.path()), QStringLiteral("html"), false);
    REQUIRE(ok);

    const auto files = listFilesRecursively(tmp.path());
    REQUIRE(files.size() == 2); // page + manifest
    const auto htmlFiles = filterBySuffix(files, QStringLiteral(".html"));
    REQUIRE(htmlFiles.size() == 1);
    const auto html = readAllText(htmlFiles[0]);
    REQUIRE(html.contains(QStringLiteral("Hello")));
    REQUIRE(html.contains(QStringLiteral("<")));
    REQUIRE(html.contains(QStringLiteral("<style>")));
    REQUIRE(html.contains(QStringLiteral("input type=\"checkbox\"")));
    // Sanitized task inputs are inert without an inline JavaScript handler.
    auto inputs = QRegularExpression(QStringLiteral("<input\\b[^>]*>")).globalMatch(html);
    int taskCount = 0;
    int checkedCount = 0;
    while (inputs.hasNext()) {
        const auto input = inputs.next().captured();
        REQUIRE(input.contains(QStringLiteral("type=\"checkbox\"")));
        REQUIRE(input.contains(QStringLiteral("disabled")));
        REQUIRE_FALSE(input.contains(QStringLiteral("onclick")));
        checkedCount += input.contains(QStringLiteral("checked")) ? 1 : 0;
        ++taskCount;
    }
    REQUIRE(taskCount == 2);
    REQUIRE(checkedCount == 1);
}

TEST_CASE("DataStore: html export includes a canonical URL for its exported file", "[qml][datastore][export][canonical]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());
    const auto notebookId = store.createNotebook(QStringLiteral("Canonical"));
    REQUIRE_FALSE(notebookId.isEmpty());
    const auto pageId = QStringLiteral("canonical-page");
    const auto title = QStringLiteral("Notes & #日本語");
    store.savePage(makePage(pageId, notebookId, title, QStringLiteral("Body")));

    for (const auto& currentTitle : {title, QStringLiteral("Renamed page")}) {
        store.renamePage(pageId, currentTitle);
        QTemporaryDir tmp;
        REQUIRE(tmp.isValid());
        REQUIRE(store.exportNotebooks({notebookId}, QUrl::fromLocalFile(tmp.path()), QStringLiteral("html"), false));
        const auto files = filterBySuffix(listFilesRecursively(tmp.path()), QStringLiteral(".html"));
        REQUIRE(files.size() == 1);
        const auto html = readAllText(files.first());
        const auto canonicalUrl = QString::fromLatin1(QUrl::toPercentEncoding(QFileInfo(files.first()).fileName()));
        const auto tag = QStringLiteral("<link rel=\"canonical\" href=\"%1\" />").arg(canonicalUrl);
        REQUIRE(html.count(tag) == 1);
        REQUIRE(html.indexOf(tag) > html.indexOf(QStringLiteral("<head>")));
        REQUIRE(html.indexOf(tag) < html.indexOf(QStringLiteral("</head>")));
        REQUIRE(store.getPage(pageId).value("contentMarkdown").toString() == QStringLiteral("Body"));
    }
}

TEST_CASE("DataStore: html export rewrites zinc page links", "[qml][datastore][export]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto nbId = store.createNotebook(QStringLiteral("Links"));
    REQUIRE_FALSE(nbId.isEmpty());

    const auto pageA = QStringLiteral("00000000-0000-0000-0000-0000000000aa");
    const auto pageB = QStringLiteral("00000000-0000-0000-0000-0000000000bb");

    store.savePage(makePage(pageB, nbId, QStringLiteral("Target"), QStringLiteral("B")));
    store.savePage(makePage(pageA,
                            nbId,
                            QStringLiteral("Source"),
                            QStringLiteral("[Go](zinc://page/%1)\n").arg(pageB)));

    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());

    const auto ok = store.exportNotebooks(QVariantList{nbId}, QUrl::fromLocalFile(tmp.path()), QStringLiteral("html"), false);
    REQUIRE(ok);

    const auto files = listFilesRecursively(tmp.path());
    REQUIRE(files.size() == 3); // pages + manifest
    const auto htmlFiles = filterBySuffix(files, QStringLiteral(".html"));
    REQUIRE(htmlFiles.size() == 2);

    QString sourceHtml;
    for (const auto& f : htmlFiles) {
        if (QFileInfo(f).fileName() == QStringLiteral("Source.html")) {
            sourceHtml = readAllText(f);
            break;
        }
    }
    REQUIRE_FALSE(sourceHtml.isEmpty());

    const auto expectedTarget = QStringLiteral("Target.html");
    REQUIRE(sourceHtml.contains(expectedTarget));
    REQUIRE(sourceHtml.contains(QStringLiteral(">Target</a>")));
    REQUIRE_FALSE(sourceHtml.contains(QStringLiteral("href=\"zinc://page/")));
}

TEST_CASE("DataStore: export respects selected notebooks", "[qml][datastore][export]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    const auto aId = store.createNotebook(QStringLiteral("A"));
    const auto bId = store.createNotebook(QStringLiteral("B"));
    REQUIRE_FALSE(aId.isEmpty());
    REQUIRE_FALSE(bId.isEmpty());

    store.savePage(makePage(QStringLiteral("pA"), aId, QStringLiteral("NoteA"), QStringLiteral("A")));
    store.savePage(makePage(QStringLiteral("pB"), bId, QStringLiteral("NoteB"), QStringLiteral("B")));

    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());

    REQUIRE(store.exportNotebooks(QVariantList{aId}, QUrl::fromLocalFile(tmp.path()), QStringLiteral("markdown"), false));
    const auto files = listFilesRecursively(tmp.path());
    REQUIRE(files.size() == 2); // page + manifest
    const auto mdFiles = filterBySuffix(files, QStringLiteral(".md"));
    REQUIRE(mdFiles.size() == 1);
    const auto text = readAllText(mdFiles[0]);
    REQUIRE(text.contains(QStringLiteral("A")));
    REQUIRE_FALSE(text.contains(QStringLiteral("B")));
}

TEST_CASE("DataStore: export rewrites attachment URLs and copies bytes", "[qml][datastore][export][attachments]") {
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

    REQUIRE(store.exportNotebooks(QVariantList{nbId}, QUrl::fromLocalFile(tmp.path()), QStringLiteral("markdown"), true));

    const auto files = listFilesRecursively(tmp.path());
    REQUIRE(files.size() == 3); // one page + one attachment + manifest

    QString pagePath;
    QString attachmentPath;
    for (const auto& p : files) {
        if (p.endsWith(QStringLiteral(".md"))) pagePath = p;
        if (p.contains(QStringLiteral("/attachments/")) && p.endsWith(QStringLiteral(".png"))) attachmentPath = p;
    }
    REQUIRE_FALSE(pagePath.isEmpty());
    REQUIRE_FALSE(attachmentPath.isEmpty());

    const auto exportedMd = readAllText(pagePath);
    REQUIRE_FALSE(exportedMd.contains(QStringLiteral("image://attachments/")));
    REQUIRE(exportedMd.contains(QStringLiteral("attachments/")));
}
