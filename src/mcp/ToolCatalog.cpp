#include "mcp/ToolCatalog.hpp"

#include <QJsonArray>
#include <QJsonValue>
#include <QStringList>

#include <cmath>
#include <limits>

namespace zinc::mcp {

namespace {

constexpr int kMinPageLimit = 1;
constexpr int kMaxPageLimit = 200;
constexpr int kMaxQueryBytes = 512;
constexpr int kMaxIdentifierBytes = 128;
constexpr int kMaxTitleBytes = 1024;
constexpr qsizetype kMaxMarkdownBytes = 4 * 1024 * 1024;

QJsonObject readOnlyAnnotations() {
    return QJsonObject{
        {QStringLiteral("readOnlyHint"), true},
        {QStringLiteral("destructiveHint"), false},
        {QStringLiteral("idempotentHint"), true},
        {QStringLiteral("openWorldHint"), false},
    };
}

QJsonObject writeAnnotations(bool idempotent) {
    return QJsonObject{
        {QStringLiteral("readOnlyHint"), false},
        {QStringLiteral("destructiveHint"), false},
        {QStringLiteral("idempotentHint"), idempotent},
        {QStringLiteral("openWorldHint"), false},
    };
}

QJsonObject makeSearchPagesTool() {
    return QJsonObject{
        {QStringLiteral("name"), QStringLiteral("zinc_search_pages")},
        {QStringLiteral("description"),
         QStringLiteral("Search saved page titles and Markdown content in the Zinc workspace and return matching page IDs, titles, and snippets.")},
        {QStringLiteral("inputSchema"),
         QJsonObject{
             {QStringLiteral("type"), QStringLiteral("object")},
             {QStringLiteral("additionalProperties"), false},
             {QStringLiteral("required"), QJsonArray{QStringLiteral("query")}},
             {QStringLiteral("properties"),
              QJsonObject{
                  {QStringLiteral("query"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxQueryBytes},
                       {QStringLiteral("description"), QStringLiteral("Search query text.")},
                   }},
                  {QStringLiteral("limit"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("integer")},
                       {QStringLiteral("minimum"), kMinPageLimit},
                       {QStringLiteral("maximum"), kMaxPageLimit},
                       {QStringLiteral("default"), 50},
                       {QStringLiteral("description"), QStringLiteral("Maximum number of results to return (1-200).")},
                   }},
                  {QStringLiteral("offset"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("integer")},
                       {QStringLiteral("minimum"), 0},
                       {QStringLiteral("default"), 0},
                       {QStringLiteral("description"), QStringLiteral("Pagination offset (0 or greater).")},
                   }},
              }},
         }},
        {QStringLiteral("annotations"), readOnlyAnnotations()},
    };
}

QJsonObject makeGetPageTool() {
    return QJsonObject{
        {QStringLiteral("name"), QStringLiteral("zinc_get_page")},
        {QStringLiteral("description"),
         QStringLiteral("Read a Zinc page's metadata and current Markdown content by pageId.")},
        {QStringLiteral("inputSchema"),
         QJsonObject{
             {QStringLiteral("type"), QStringLiteral("object")},
             {QStringLiteral("additionalProperties"), false},
             {QStringLiteral("required"), QJsonArray{QStringLiteral("pageId")}},
             {QStringLiteral("properties"),
              QJsonObject{
                  {QStringLiteral("pageId"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxIdentifierBytes},
                       {QStringLiteral("description"), QStringLiteral("Unique ID of the page to read.")},
                   }},
              }},
         }},
        {QStringLiteral("annotations"), readOnlyAnnotations()},
    };
}

QJsonObject makeListNotebooksTool() {
    return QJsonObject{
        {QStringLiteral("name"), QStringLiteral("zinc_list_notebooks")},
        {QStringLiteral("description"),
         QStringLiteral("List notebooks in the selected Zinc workspace with their non-trashed page counts.")},
        {QStringLiteral("inputSchema"),
         QJsonObject{
             {QStringLiteral("type"), QStringLiteral("object")},
             {QStringLiteral("additionalProperties"), false},
             {QStringLiteral("properties"),
              QJsonObject{
                  {QStringLiteral("limit"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("integer")},
                       {QStringLiteral("minimum"), kMinPageLimit},
                       {QStringLiteral("maximum"), kMaxPageLimit},
                       {QStringLiteral("default"), 50},
                       {QStringLiteral("description"), QStringLiteral("Maximum number of notebooks to return (1-200).")},
                   }},
                  {QStringLiteral("offset"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("integer")},
                       {QStringLiteral("minimum"), 0},
                       {QStringLiteral("default"), 0},
                       {QStringLiteral("description"), QStringLiteral("Pagination offset (0 or greater).")},
                   }},
              }},
         }},
        {QStringLiteral("annotations"), readOnlyAnnotations()},
    };
}

QJsonObject makeListPagesTool() {
    return QJsonObject{
        {QStringLiteral("name"), QStringLiteral("zinc_list_pages")},
        {QStringLiteral("description"),
         QStringLiteral("List non-trashed pages in the Zinc workspace, optionally filtered by notebookId, parentPageId, or loose.")},
        {QStringLiteral("inputSchema"),
         QJsonObject{
             {QStringLiteral("type"), QStringLiteral("object")},
             {QStringLiteral("additionalProperties"), false},
             {QStringLiteral("properties"),
              QJsonObject{
                  {QStringLiteral("notebookId"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxIdentifierBytes},
                       {QStringLiteral("description"), QStringLiteral("Filter pages belonging to this notebook ID.")},
                   }},
                  {QStringLiteral("parentPageId"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxIdentifierBytes},
                       {QStringLiteral("description"), QStringLiteral("Filter direct child pages of this parent page ID.")},
                   }},
                  {QStringLiteral("loose"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("boolean")},
                       {QStringLiteral("description"), QStringLiteral("If true, list only loose pages not in any notebook (cannot combine with notebookId or parentPageId).")},
                   }},
                  {QStringLiteral("limit"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("integer")},
                       {QStringLiteral("minimum"), kMinPageLimit},
                       {QStringLiteral("maximum"), kMaxPageLimit},
                       {QStringLiteral("default"), 50},
                       {QStringLiteral("description"), QStringLiteral("Maximum number of pages to return (1-200).")},
                   }},
                  {QStringLiteral("offset"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("integer")},
                       {QStringLiteral("minimum"), 0},
                       {QStringLiteral("default"), 0},
                       {QStringLiteral("description"), QStringLiteral("Pagination offset (0 or greater).")},
                   }},
              }},
         }},
        {QStringLiteral("annotations"), readOnlyAnnotations()},
    };
}

QJsonObject makeCreatePageTool() {
    return QJsonObject{
        {QStringLiteral("name"), QStringLiteral("zinc_create_page")},
        {QStringLiteral("description"),
         QStringLiteral("Create a new empty page in a notebook, under a parent page (subpage), or as a loose note.")},
        {QStringLiteral("inputSchema"),
         QJsonObject{
             {QStringLiteral("type"), QStringLiteral("object")},
             {QStringLiteral("additionalProperties"), false},
             {QStringLiteral("required"), QJsonArray{QStringLiteral("title")}},
             {QStringLiteral("properties"),
              QJsonObject{
                  {QStringLiteral("title"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxTitleBytes},
                       {QStringLiteral("description"), QStringLiteral("Title for the new page.")},
                   }},
                  {QStringLiteral("notebookId"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxIdentifierBytes},
                       {QStringLiteral("description"), QStringLiteral("Destination notebook ID (cannot combine with parentPageId or loose).")},
                   }},
                  {QStringLiteral("parentPageId"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxIdentifierBytes},
                       {QStringLiteral("description"), QStringLiteral("Parent page ID to create a subpage under (cannot combine with notebookId or loose).")},
                   }},
                  {QStringLiteral("loose"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("boolean")},
                       {QStringLiteral("description"), QStringLiteral("If true, create as a loose note outside any notebook.")},
                   }},
              }},
         }},
        {QStringLiteral("annotations"), writeAnnotations(false)},
    };
}

QJsonObject makeSetPageMarkdownTool() {
    return QJsonObject{
        {QStringLiteral("name"), QStringLiteral("zinc_set_page_markdown")},
        {QStringLiteral("description"),
         QStringLiteral("Replace a page's full Markdown content. Call zinc_get_page first to obtain the current revision and pass it as expectedRevision.")},
        {QStringLiteral("inputSchema"),
         QJsonObject{
             {QStringLiteral("type"), QStringLiteral("object")},
             {QStringLiteral("additionalProperties"), false},
             {QStringLiteral("required"),
              QJsonArray{QStringLiteral("pageId"), QStringLiteral("expectedRevision"), QStringLiteral("markdown")}},
             {QStringLiteral("properties"),
              QJsonObject{
                  {QStringLiteral("pageId"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxIdentifierBytes},
                       {QStringLiteral("description"), QStringLiteral("ID of the page to update.")},
                   }},
                  {QStringLiteral("expectedRevision"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxIdentifierBytes},
                       {QStringLiteral("description"), QStringLiteral("Current revision token obtained from zinc_get_page or a prior edit.")},
                   }},
                  {QStringLiteral("markdown"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("maxLength"), static_cast<qint64>(kMaxMarkdownBytes)},
                       {QStringLiteral("description"), QStringLiteral("New full Markdown content for the page.")},
                   }},
                  {QStringLiteral("flush"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("boolean")},
                       {QStringLiteral("default"), false},
                       {QStringLiteral("description"), QStringLiteral("If true and the page is open in the Zinc GUI, flush autosave to disk immediately.")},
                   }},
              }},
         }},
        {QStringLiteral("annotations"), writeAnnotations(false)},
    };
}

QJsonObject makeRenamePageTool() {
    return QJsonObject{
        {QStringLiteral("name"), QStringLiteral("zinc_rename_page")},
        {QStringLiteral("description"), QStringLiteral("Rename an existing Zinc page.")},
        {QStringLiteral("inputSchema"),
         QJsonObject{
             {QStringLiteral("type"), QStringLiteral("object")},
             {QStringLiteral("additionalProperties"), false},
             {QStringLiteral("required"), QJsonArray{QStringLiteral("pageId"), QStringLiteral("title")}},
             {QStringLiteral("properties"),
              QJsonObject{
                  {QStringLiteral("pageId"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxIdentifierBytes},
                       {QStringLiteral("description"), QStringLiteral("ID of the page to rename.")},
                   }},
                  {QStringLiteral("title"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxTitleBytes},
                       {QStringLiteral("description"), QStringLiteral("New title for the page.")},
                   }},
              }},
         }},
        {QStringLiteral("annotations"), writeAnnotations(true)},
    };
}

QJsonObject makeMovePageTool() {
    return QJsonObject{
        {QStringLiteral("name"), QStringLiteral("zinc_move_page")},
        {QStringLiteral("description"),
         QStringLiteral("Move a page and its subtree to a notebook, under a parent page, or to loose notes. Provide exactly one destination.")},
        {QStringLiteral("inputSchema"),
         QJsonObject{
             {QStringLiteral("type"), QStringLiteral("object")},
             {QStringLiteral("additionalProperties"), false},
             {QStringLiteral("required"), QJsonArray{QStringLiteral("pageId")}},
             {QStringLiteral("properties"),
              QJsonObject{
                  {QStringLiteral("pageId"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxIdentifierBytes},
                       {QStringLiteral("description"), QStringLiteral("ID of the page to move.")},
                   }},
                  {QStringLiteral("notebookId"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxIdentifierBytes},
                       {QStringLiteral("description"), QStringLiteral("Destination notebook ID.")},
                   }},
                  {QStringLiteral("parentPageId"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxIdentifierBytes},
                       {QStringLiteral("description"), QStringLiteral("Destination parent page ID.")},
                   }},
                  {QStringLiteral("loose"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("boolean")},
                       {QStringLiteral("description"), QStringLiteral("If true, move the page to loose notes.")},
                   }},
              }},
         }},
        {QStringLiteral("annotations"), writeAnnotations(true)},
    };
}

QJsonObject makeCreateNotebookTool() {
    return QJsonObject{
        {QStringLiteral("name"), QStringLiteral("zinc_create_notebook")},
        {QStringLiteral("description"), QStringLiteral("Create a new notebook in the Zinc workspace.")},
        {QStringLiteral("inputSchema"),
         QJsonObject{
             {QStringLiteral("type"), QStringLiteral("object")},
             {QStringLiteral("additionalProperties"), false},
             {QStringLiteral("required"), QJsonArray{QStringLiteral("name")}},
             {QStringLiteral("properties"),
              QJsonObject{
                  {QStringLiteral("name"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxTitleBytes},
                       {QStringLiteral("description"), QStringLiteral("Name for the new notebook.")},
                   }},
              }},
         }},
        {QStringLiteral("annotations"), writeAnnotations(false)},
    };
}

QJsonObject makeRenameNotebookTool() {
    return QJsonObject{
        {QStringLiteral("name"), QStringLiteral("zinc_rename_notebook")},
        {QStringLiteral("description"), QStringLiteral("Rename an existing Zinc notebook.")},
        {QStringLiteral("inputSchema"),
         QJsonObject{
             {QStringLiteral("type"), QStringLiteral("object")},
             {QStringLiteral("additionalProperties"), false},
             {QStringLiteral("required"), QJsonArray{QStringLiteral("notebookId"), QStringLiteral("name")}},
             {QStringLiteral("properties"),
              QJsonObject{
                  {QStringLiteral("notebookId"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxIdentifierBytes},
                       {QStringLiteral("description"), QStringLiteral("ID of the notebook to rename.")},
                   }},
                  {QStringLiteral("name"),
                   QJsonObject{
                       {QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("minLength"), 1},
                       {QStringLiteral("maxLength"), kMaxTitleBytes},
                       {QStringLiteral("description"), QStringLiteral("New name for the notebook.")},
                   }},
              }},
         }},
        {QStringLiteral("annotations"), writeAnnotations(true)},
    };
}

bool isWriteTool(const QString& toolName) {
    return toolName == QLatin1String("zinc_create_page")
        || toolName == QLatin1String("zinc_set_page_markdown")
        || toolName == QLatin1String("zinc_rename_page")
        || toolName == QLatin1String("zinc_move_page")
        || toolName == QLatin1String("zinc_create_notebook")
        || toolName == QLatin1String("zinc_rename_notebook");
}

bool parseExactInt(const QJsonValue& val, int minVal, int maxVal, int* out, const QString& fieldName, QString* err) {
    if (!val.isDouble()) {
        *err = QStringLiteral("Invalid argument '%1': expected an integer").arg(fieldName);
        return false;
    }
    const double d = val.toDouble();
    if (!std::isfinite(d) || std::trunc(d) != d) {
        *err = QStringLiteral("Invalid argument '%1': expected an integer").arg(fieldName);
        return false;
    }
    if (d < static_cast<double>(minVal) || d > static_cast<double>(maxVal)) {
        *err = QStringLiteral("Invalid argument '%1': must be between %2 and %3")
                   .arg(fieldName)
                   .arg(minVal)
                   .arg(maxVal);
        return false;
    }
    *out = static_cast<int>(d);
    return true;
}

bool parseStrictBool(const QJsonValue& val, const QString& fieldName, bool* out, QString* err) {
    if (!val.isBool()) {
        *err = QStringLiteral("Invalid argument '%1': expected a boolean").arg(fieldName);
        return false;
    }
    *out = val.toBool();
    return true;
}

bool validateBoundedString(
    const QJsonValue& val,
    qsizetype maxBytes,
    bool allowEmpty,
    const QString& fieldName,
    QString* out,
    QString* err) {
    if (!val.isString()) {
        *err = QStringLiteral("Invalid argument '%1': expected a string").arg(fieldName);
        return false;
    }
    const QString str = val.toString();
    if (str.contains(QChar(0))) {
        *err = QStringLiteral("Invalid argument '%1': contains invalid null character").arg(fieldName);
        return false;
    }
    if (!allowEmpty && str.trimmed().isEmpty()) {
        *err = QStringLiteral("Invalid argument '%1': must be non-empty").arg(fieldName);
        return false;
    }
    if (str.toUtf8().size() > maxBytes) {
        *err = QStringLiteral("Invalid argument '%1': exceeds maximum length of %2 bytes")
                   .arg(fieldName)
                   .arg(maxBytes);
        return false;
    }
    *out = str;
    return true;
}

bool checkAllowedKeys(const QJsonObject& obj, const QStringList& allowed, QString* err) {
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
        if (!allowed.contains(it.key())) {
            *err = QStringLiteral("Unknown argument '%1'").arg(it.key());
            return false;
        }
    }
    return true;
}

bool parsePaginationArgs(const QJsonObject& arguments, QJsonObject* zincParams, QString* err) {
    if (arguments.contains(QStringLiteral("limit"))) {
        int limit = 0;
        if (!parseExactInt(arguments.value(QStringLiteral("limit")), kMinPageLimit, kMaxPageLimit,
                           &limit, QStringLiteral("limit"), err)) {
            return false;
        }
        zincParams->insert(QStringLiteral("limit"), limit);
    }
    if (arguments.contains(QStringLiteral("offset"))) {
        int offset = 0;
        if (!parseExactInt(arguments.value(QStringLiteral("offset")), 0, std::numeric_limits<int>::max(),
                           &offset, QStringLiteral("offset"), err)) {
            return false;
        }
        zincParams->insert(QStringLiteral("offset"), offset);
    }
    return true;
}

QString formatSearchPagesText(const QJsonObject& zincResult) {
    const QJsonArray results = zincResult.value(QStringLiteral("results")).toArray();
    const int total = zincResult.value(QStringLiteral("total")).toInt(results.size());
    const bool hasMore = zincResult.value(QStringLiteral("hasMore")).toBool(false);

    QStringList lines;
    lines << QStringLiteral("Found %1 result(s) (showing %2%3):")
                 .arg(total)
                 .arg(results.size())
                 .arg(hasMore ? QStringLiteral(", more available") : QString());
    for (const QJsonValue& itemVal : results) {
        const QJsonObject item = itemVal.toObject();
        const QString pageId = item.value(QStringLiteral("pageId")).toString();
        const QString title = item.value(QStringLiteral("pageTitle")).toString();
        const int blockIndex = item.value(QStringLiteral("blockIndex")).toInt(0);
        const QString snippet = item.value(QStringLiteral("snippet")).toString();
        lines << QStringLiteral("- %1 (pageId: %2, block: %3): %4")
                     .arg(title, pageId)
                     .arg(blockIndex)
                     .arg(snippet);
    }
    return lines.join(QLatin1Char('\n'));
}

QString formatGetPageText(const QJsonObject& zincResult) {
    const QJsonObject page = zincResult.value(QStringLiteral("page")).toObject();
    const QString title = page.value(QStringLiteral("title")).toString();
    const QString pageId = page.value(QStringLiteral("pageId")).toString();
    const QJsonValue nbVal = page.value(QStringLiteral("notebookId"));
    const QString notebookId = nbVal.isString() ? nbVal.toString() : QStringLiteral("(loose)");
    const QString revision = page.value(QStringLiteral("revision")).toString();
    const bool readOnly = page.value(QStringLiteral("readOnly")).toBool(false);
    const QString markdown = zincResult.value(QStringLiteral("markdown")).toString();

    QStringList header;
    header << QStringLiteral("Title: %1").arg(title);
    header << QStringLiteral("Page ID: %1").arg(pageId);
    header << QStringLiteral("Notebook ID: %1").arg(notebookId);
    header << QStringLiteral("Revision: %1").arg(revision);
    header << QStringLiteral("Read-Only: %1").arg(readOnly ? QStringLiteral("true") : QStringLiteral("false"));
    if (markdown.isEmpty()) {
        return header.join(QLatin1Char('\n'));
    }
    return header.join(QLatin1Char('\n')) + QStringLiteral("\n\n") + markdown;
}

QString formatListNotebooksText(const QJsonObject& zincResult) {
    const QJsonArray notebooks = zincResult.value(QStringLiteral("notebooks")).toArray();
    const int total = zincResult.value(QStringLiteral("total")).toInt(notebooks.size());
    const bool hasMore = zincResult.value(QStringLiteral("hasMore")).toBool(false);

    QStringList lines;
    lines << QStringLiteral("Found %1 notebook(s) (showing %2%3):")
                 .arg(total)
                 .arg(notebooks.size())
                 .arg(hasMore ? QStringLiteral(", more available") : QString());
    for (const QJsonValue& nbVal : notebooks) {
        const QJsonObject nb = nbVal.toObject();
        const QString notebookId = nb.value(QStringLiteral("notebookId")).toString();
        const QString name = nb.value(QStringLiteral("name")).toString();
        const int pageCount = nb.value(QStringLiteral("pageCount")).toInt(0);
        lines << QStringLiteral("- %1 (notebookId: %2, pages: %3)")
                     .arg(name, notebookId)
                     .arg(pageCount);
    }
    return lines.join(QLatin1Char('\n'));
}

QString formatListPagesText(const QJsonObject& zincResult) {
    const QJsonArray pages = zincResult.value(QStringLiteral("pages")).toArray();
    const int total = zincResult.value(QStringLiteral("total")).toInt(pages.size());
    const bool hasMore = zincResult.value(QStringLiteral("hasMore")).toBool(false);

    QStringList lines;
    lines << QStringLiteral("Found %1 page(s) (showing %2%3):")
                 .arg(total)
                 .arg(pages.size())
                 .arg(hasMore ? QStringLiteral(", more available") : QString());
    for (const QJsonValue& pVal : pages) {
        const QJsonObject p = pVal.toObject();
        const QString pageId = p.value(QStringLiteral("pageId")).toString();
        const QString title = p.value(QStringLiteral("title")).toString();
        const QJsonValue nbVal = p.value(QStringLiteral("notebookId"));
        const QString nb = nbVal.isString() ? nbVal.toString() : QStringLiteral("loose");
        const QJsonValue parentVal = p.value(QStringLiteral("parentId"));
        const QString parent = parentVal.isString() ? parentVal.toString() : QStringLiteral("none");
        lines << QStringLiteral("- %1 (pageId: %2, notebookId: %3, parentId: %4)")
                     .arg(title, pageId, nb, parent);
    }
    return lines.join(QLatin1Char('\n'));
}

QString formatCreatePageText(const QJsonObject& zincResult) {
    return QStringLiteral("Created page (pageId: %1, durability: %2).")
        .arg(zincResult.value(QStringLiteral("pageId")).toString(),
             zincResult.value(QStringLiteral("durability")).toString());
}

QString formatSetPageMarkdownText(const QJsonObject& zincResult) {
    return QStringLiteral("Updated page markdown (pageId: %1, revision: %2, durability: %3).")
        .arg(zincResult.value(QStringLiteral("pageId")).toString(),
             zincResult.value(QStringLiteral("revision")).toString(),
             zincResult.value(QStringLiteral("durability")).toString());
}

QString formatRenamePageText(const QJsonObject& zincResult) {
    return QStringLiteral("Renamed page (pageId: %1, title: %2, durability: %3).")
        .arg(zincResult.value(QStringLiteral("pageId")).toString(),
             zincResult.value(QStringLiteral("title")).toString(),
             zincResult.value(QStringLiteral("durability")).toString());
}

QString formatMovePageText(const QJsonObject& zincResult) {
    const QJsonValue nbVal = zincResult.value(QStringLiteral("notebookId"));
    const QString nb = nbVal.isString() ? nbVal.toString() : QStringLiteral("loose");
    const QJsonValue parentVal = zincResult.value(QStringLiteral("parentId"));
    const QString parent = parentVal.isString() ? parentVal.toString() : QStringLiteral("none");
    return QStringLiteral("Moved page (pageId: %1, notebookId: %2, parentId: %3, depth: %4, durability: %5).")
        .arg(zincResult.value(QStringLiteral("pageId")).toString(), nb, parent)
        .arg(zincResult.value(QStringLiteral("depth")).toInt(0))
        .arg(zincResult.value(QStringLiteral("durability")).toString());
}

QString formatCreateNotebookText(const QJsonObject& zincResult) {
    return QStringLiteral("Created notebook (notebookId: %1, durability: %2).")
        .arg(zincResult.value(QStringLiteral("notebookId")).toString(),
             zincResult.value(QStringLiteral("durability")).toString());
}

QString formatRenameNotebookText(const QJsonObject& zincResult) {
    return QStringLiteral("Renamed notebook (notebookId: %1, name: %2, durability: %3).")
        .arg(zincResult.value(QStringLiteral("notebookId")).toString(),
             zincResult.value(QStringLiteral("name")).toString(),
             zincResult.value(QStringLiteral("durability")).toString());
}

} // namespace

QJsonObject listToolsResult(bool readOnly) {
    QJsonArray tools{
        makeSearchPagesTool(),
        makeGetPageTool(),
        makeListNotebooksTool(),
        makeListPagesTool(),
    };
    if (!readOnly) {
        tools.append(makeCreatePageTool());
        tools.append(makeSetPageMarkdownTool());
        tools.append(makeRenamePageTool());
        tools.append(makeMovePageTool());
        tools.append(makeCreateNotebookTool());
        tools.append(makeRenameNotebookTool());
    }
    return QJsonObject{{QStringLiteral("tools"), tools}};
}

ToolCallMapping validateAndMapToolCall(const QString& toolName, const QJsonObject& arguments, bool readOnly) {
    if (readOnly && isWriteTool(toolName)) {
        return {std::nullopt, QStringLiteral("Tool '%1' is disabled in read-only mode").arg(toolName)};
    }

    QString err;
    QJsonObject zincParams;

    if (toolName == QLatin1String("zinc_search_pages")) {
        if (!checkAllowedKeys(arguments, {QStringLiteral("query"), QStringLiteral("limit"), QStringLiteral("offset")}, &err)) {
            return {std::nullopt, err};
        }
        if (!arguments.contains(QStringLiteral("query"))) {
            return {std::nullopt, QStringLiteral("Missing required argument 'query'")};
        }
        QString query;
        if (!validateBoundedString(arguments.value(QStringLiteral("query")), kMaxQueryBytes, false,
                                   QStringLiteral("query"), &query, &err)) {
            return {std::nullopt, err};
        }
        zincParams.insert(QStringLiteral("query"), query);
        if (!parsePaginationArgs(arguments, &zincParams, &err)) {
            return {std::nullopt, err};
        }
        return {MappedToolCall{toolName, QStringLiteral("pages.search"), zincParams}, {}};
    }

    if (toolName == QLatin1String("zinc_get_page")) {
        if (!checkAllowedKeys(arguments, {QStringLiteral("pageId")}, &err)) {
            return {std::nullopt, err};
        }
        if (!arguments.contains(QStringLiteral("pageId"))) {
            return {std::nullopt, QStringLiteral("Missing required argument 'pageId'")};
        }
        QString pageId;
        if (!validateBoundedString(arguments.value(QStringLiteral("pageId")), kMaxIdentifierBytes, false,
                                   QStringLiteral("pageId"), &pageId, &err)) {
            return {std::nullopt, err};
        }
        zincParams.insert(QStringLiteral("pageId"), pageId);
        return {MappedToolCall{toolName, QStringLiteral("pages.get"), zincParams}, {}};
    }

    if (toolName == QLatin1String("zinc_list_notebooks")) {
        if (!checkAllowedKeys(arguments, {QStringLiteral("limit"), QStringLiteral("offset")}, &err)) {
            return {std::nullopt, err};
        }
        if (!parsePaginationArgs(arguments, &zincParams, &err)) {
            return {std::nullopt, err};
        }
        return {MappedToolCall{toolName, QStringLiteral("notebooks.list"), zincParams}, {}};
    }

    if (toolName == QLatin1String("zinc_list_pages")) {
        if (!checkAllowedKeys(arguments,
                              {QStringLiteral("notebookId"), QStringLiteral("parentPageId"),
                               QStringLiteral("loose"), QStringLiteral("limit"), QStringLiteral("offset")},
                              &err)) {
            return {std::nullopt, err};
        }
        bool hasNotebook = false;
        bool hasParent = false;
        bool loose = false;
        if (arguments.contains(QStringLiteral("notebookId"))) {
            QString nbId;
            if (!validateBoundedString(arguments.value(QStringLiteral("notebookId")), kMaxIdentifierBytes, false,
                                       QStringLiteral("notebookId"), &nbId, &err)) {
                return {std::nullopt, err};
            }
            zincParams.insert(QStringLiteral("notebookId"), nbId);
            hasNotebook = true;
        }
        if (arguments.contains(QStringLiteral("parentPageId"))) {
            QString parentId;
            if (!validateBoundedString(arguments.value(QStringLiteral("parentPageId")), kMaxIdentifierBytes, false,
                                       QStringLiteral("parentPageId"), &parentId, &err)) {
                return {std::nullopt, err};
            }
            zincParams.insert(QStringLiteral("parentPageId"), parentId);
            hasParent = true;
        }
        if (arguments.contains(QStringLiteral("loose"))) {
            if (!parseStrictBool(arguments.value(QStringLiteral("loose")), QStringLiteral("loose"), &loose, &err)) {
                return {std::nullopt, err};
            }
            zincParams.insert(QStringLiteral("loose"), loose);
        }
        if (loose && (hasNotebook || hasParent)) {
            return {std::nullopt, QStringLiteral("Invalid arguments: 'loose' cannot be combined with 'notebookId' or 'parentPageId'")};
        }
        if (!parsePaginationArgs(arguments, &zincParams, &err)) {
            return {std::nullopt, err};
        }
        return {MappedToolCall{toolName, QStringLiteral("pages.list"), zincParams}, {}};
    }

    if (toolName == QLatin1String("zinc_create_page")) {
        if (!checkAllowedKeys(arguments,
                              {QStringLiteral("title"), QStringLiteral("notebookId"),
                               QStringLiteral("parentPageId"), QStringLiteral("loose")},
                              &err)) {
            return {std::nullopt, err};
        }
        if (!arguments.contains(QStringLiteral("title"))) {
            return {std::nullopt, QStringLiteral("Missing required argument 'title'")};
        }
        QString title;
        if (!validateBoundedString(arguments.value(QStringLiteral("title")), kMaxTitleBytes, false,
                                   QStringLiteral("title"), &title, &err)) {
            return {std::nullopt, err};
        }
        zincParams.insert(QStringLiteral("title"), title);

        bool hasNotebook = false;
        bool hasParent = false;
        bool loose = false;
        if (arguments.contains(QStringLiteral("notebookId"))) {
            QString nbId;
            if (!validateBoundedString(arguments.value(QStringLiteral("notebookId")), kMaxIdentifierBytes, false,
                                       QStringLiteral("notebookId"), &nbId, &err)) {
                return {std::nullopt, err};
            }
            zincParams.insert(QStringLiteral("notebookId"), nbId);
            hasNotebook = true;
        }
        if (arguments.contains(QStringLiteral("parentPageId"))) {
            QString parentId;
            if (!validateBoundedString(arguments.value(QStringLiteral("parentPageId")), kMaxIdentifierBytes, false,
                                       QStringLiteral("parentPageId"), &parentId, &err)) {
                return {std::nullopt, err};
            }
            zincParams.insert(QStringLiteral("parentPageId"), parentId);
            hasParent = true;
        }
        if (arguments.contains(QStringLiteral("loose"))) {
            if (!parseStrictBool(arguments.value(QStringLiteral("loose")), QStringLiteral("loose"), &loose, &err)) {
                return {std::nullopt, err};
            }
            zincParams.insert(QStringLiteral("loose"), loose);
        }
        if (hasParent && (hasNotebook || loose)) {
            return {std::nullopt, QStringLiteral("Invalid arguments: 'parentPageId' cannot be combined with 'notebookId' or 'loose'")};
        }
        if (loose && hasNotebook) {
            return {std::nullopt, QStringLiteral("Invalid arguments: 'loose' cannot be combined with 'notebookId'")};
        }
        return {MappedToolCall{toolName, QStringLiteral("pages.create"), zincParams}, {}};
    }

    if (toolName == QLatin1String("zinc_set_page_markdown")) {
        if (!checkAllowedKeys(arguments,
                              {QStringLiteral("pageId"), QStringLiteral("expectedRevision"),
                               QStringLiteral("markdown"), QStringLiteral("flush")},
                              &err)) {
            return {std::nullopt, err};
        }
        if (!arguments.contains(QStringLiteral("pageId"))) {
            return {std::nullopt, QStringLiteral("Missing required argument 'pageId'")};
        }
        if (!arguments.contains(QStringLiteral("expectedRevision"))) {
            return {std::nullopt, QStringLiteral("Missing required argument 'expectedRevision'")};
        }
        if (!arguments.contains(QStringLiteral("markdown"))) {
            return {std::nullopt, QStringLiteral("Missing required argument 'markdown'")};
        }
        QString pageId;
        if (!validateBoundedString(arguments.value(QStringLiteral("pageId")), kMaxIdentifierBytes, false,
                                   QStringLiteral("pageId"), &pageId, &err)) {
            return {std::nullopt, err};
        }
        QString expectedRevision;
        if (!validateBoundedString(arguments.value(QStringLiteral("expectedRevision")), kMaxIdentifierBytes, false,
                                   QStringLiteral("expectedRevision"), &expectedRevision, &err)) {
            return {std::nullopt, err};
        }
        QString markdown;
        if (!validateBoundedString(arguments.value(QStringLiteral("markdown")), kMaxMarkdownBytes, true,
                                   QStringLiteral("markdown"), &markdown, &err)) {
            return {std::nullopt, err};
        }
        zincParams.insert(QStringLiteral("pageId"), pageId);
        zincParams.insert(QStringLiteral("expectedRevision"), expectedRevision);
        zincParams.insert(QStringLiteral("markdown"), markdown);
        if (arguments.contains(QStringLiteral("flush"))) {
            bool flush = false;
            if (!parseStrictBool(arguments.value(QStringLiteral("flush")), QStringLiteral("flush"), &flush, &err)) {
                return {std::nullopt, err};
            }
            zincParams.insert(QStringLiteral("flush"), flush);
        }
        return {MappedToolCall{toolName, QStringLiteral("pages.setMarkdown"), zincParams}, {}};
    }

    if (toolName == QLatin1String("zinc_rename_page")) {
        if (!checkAllowedKeys(arguments, {QStringLiteral("pageId"), QStringLiteral("title")}, &err)) {
            return {std::nullopt, err};
        }
        if (!arguments.contains(QStringLiteral("pageId"))) {
            return {std::nullopt, QStringLiteral("Missing required argument 'pageId'")};
        }
        if (!arguments.contains(QStringLiteral("title"))) {
            return {std::nullopt, QStringLiteral("Missing required argument 'title'")};
        }
        QString pageId;
        if (!validateBoundedString(arguments.value(QStringLiteral("pageId")), kMaxIdentifierBytes, false,
                                   QStringLiteral("pageId"), &pageId, &err)) {
            return {std::nullopt, err};
        }
        QString title;
        if (!validateBoundedString(arguments.value(QStringLiteral("title")), kMaxTitleBytes, false,
                                   QStringLiteral("title"), &title, &err)) {
            return {std::nullopt, err};
        }
        zincParams.insert(QStringLiteral("pageId"), pageId);
        zincParams.insert(QStringLiteral("title"), title);
        return {MappedToolCall{toolName, QStringLiteral("pages.rename"), zincParams}, {}};
    }

    if (toolName == QLatin1String("zinc_move_page")) {
        if (!checkAllowedKeys(arguments,
                              {QStringLiteral("pageId"), QStringLiteral("notebookId"),
                               QStringLiteral("parentPageId"), QStringLiteral("loose")},
                              &err)) {
            return {std::nullopt, err};
        }
        if (!arguments.contains(QStringLiteral("pageId"))) {
            return {std::nullopt, QStringLiteral("Missing required argument 'pageId'")};
        }
        QString pageId;
        if (!validateBoundedString(arguments.value(QStringLiteral("pageId")), kMaxIdentifierBytes, false,
                                   QStringLiteral("pageId"), &pageId, &err)) {
            return {std::nullopt, err};
        }
        zincParams.insert(QStringLiteral("pageId"), pageId);

        int destCount = 0;
        if (arguments.contains(QStringLiteral("notebookId"))) {
            QString nbId;
            if (!validateBoundedString(arguments.value(QStringLiteral("notebookId")), kMaxIdentifierBytes, false,
                                       QStringLiteral("notebookId"), &nbId, &err)) {
                return {std::nullopt, err};
            }
            zincParams.insert(QStringLiteral("notebookId"), nbId);
            ++destCount;
        }
        if (arguments.contains(QStringLiteral("parentPageId"))) {
            QString parentId;
            if (!validateBoundedString(arguments.value(QStringLiteral("parentPageId")), kMaxIdentifierBytes, false,
                                       QStringLiteral("parentPageId"), &parentId, &err)) {
                return {std::nullopt, err};
            }
            zincParams.insert(QStringLiteral("parentPageId"), parentId);
            ++destCount;
        }
        if (arguments.contains(QStringLiteral("loose"))) {
            bool loose = false;
            if (!parseStrictBool(arguments.value(QStringLiteral("loose")), QStringLiteral("loose"), &loose, &err)) {
                return {std::nullopt, err};
            }
            zincParams.insert(QStringLiteral("loose"), loose);
            if (loose) {
                ++destCount;
            }
        }
        if (destCount != 1) {
            return {std::nullopt, QStringLiteral("Invalid arguments: provide exactly one of 'notebookId', 'parentPageId', or 'loose: true'")};
        }
        return {MappedToolCall{toolName, QStringLiteral("pages.move"), zincParams}, {}};
    }

    if (toolName == QLatin1String("zinc_create_notebook")) {
        if (!checkAllowedKeys(arguments, {QStringLiteral("name")}, &err)) {
            return {std::nullopt, err};
        }
        if (!arguments.contains(QStringLiteral("name"))) {
            return {std::nullopt, QStringLiteral("Missing required argument 'name'")};
        }
        QString name;
        if (!validateBoundedString(arguments.value(QStringLiteral("name")), kMaxTitleBytes, false,
                                   QStringLiteral("name"), &name, &err)) {
            return {std::nullopt, err};
        }
        zincParams.insert(QStringLiteral("name"), name);
        return {MappedToolCall{toolName, QStringLiteral("notebooks.create"), zincParams}, {}};
    }

    if (toolName == QLatin1String("zinc_rename_notebook")) {
        if (!checkAllowedKeys(arguments, {QStringLiteral("notebookId"), QStringLiteral("name")}, &err)) {
            return {std::nullopt, err};
        }
        if (!arguments.contains(QStringLiteral("notebookId"))) {
            return {std::nullopt, QStringLiteral("Missing required argument 'notebookId'")};
        }
        if (!arguments.contains(QStringLiteral("name"))) {
            return {std::nullopt, QStringLiteral("Missing required argument 'name'")};
        }
        QString notebookId;
        if (!validateBoundedString(arguments.value(QStringLiteral("notebookId")), kMaxIdentifierBytes, false,
                                   QStringLiteral("notebookId"), &notebookId, &err)) {
            return {std::nullopt, err};
        }
        QString name;
        if (!validateBoundedString(arguments.value(QStringLiteral("name")), kMaxTitleBytes, false,
                                   QStringLiteral("name"), &name, &err)) {
            return {std::nullopt, err};
        }
        zincParams.insert(QStringLiteral("notebookId"), notebookId);
        zincParams.insert(QStringLiteral("name"), name);
        return {MappedToolCall{toolName, QStringLiteral("notebooks.rename"), zincParams}, {}};
    }

    return {std::nullopt, QStringLiteral("Unknown tool: %1").arg(toolName)};
}

QJsonObject formatToolSuccess(const QString& toolName, const QJsonObject& zincResult) {
    QString text;
    if (toolName == QLatin1String("zinc_search_pages")) {
        text = formatSearchPagesText(zincResult);
    } else if (toolName == QLatin1String("zinc_get_page")) {
        text = formatGetPageText(zincResult);
    } else if (toolName == QLatin1String("zinc_list_notebooks")) {
        text = formatListNotebooksText(zincResult);
    } else if (toolName == QLatin1String("zinc_list_pages")) {
        text = formatListPagesText(zincResult);
    } else if (toolName == QLatin1String("zinc_create_page")) {
        text = formatCreatePageText(zincResult);
    } else if (toolName == QLatin1String("zinc_set_page_markdown")) {
        text = formatSetPageMarkdownText(zincResult);
    } else if (toolName == QLatin1String("zinc_rename_page")) {
        text = formatRenamePageText(zincResult);
    } else if (toolName == QLatin1String("zinc_move_page")) {
        text = formatMovePageText(zincResult);
    } else if (toolName == QLatin1String("zinc_create_notebook")) {
        text = formatCreateNotebookText(zincResult);
    } else if (toolName == QLatin1String("zinc_rename_notebook")) {
        text = formatRenameNotebookText(zincResult);
    }

    return QJsonObject{
        {QStringLiteral("content"),
         QJsonArray{
             QJsonObject{
                 {QStringLiteral("type"), QStringLiteral("text")},
                 {QStringLiteral("text"), text},
             },
         }},
        {QStringLiteral("structuredContent"), zincResult},
    };
}

QJsonObject formatToolError(const QString& code, const QString& message, const QJsonObject& details) {
    const QString reason = details.value(QStringLiteral("reason")).toString();
    QString text = QStringLiteral("Zinc error [%1]: %2").arg(code, message);
    if (!reason.isEmpty()) {
        text += QStringLiteral(" (reason: %1)").arg(reason);
    }

    return QJsonObject{
        {QStringLiteral("isError"), true},
        {QStringLiteral("content"),
         QJsonArray{
             QJsonObject{
                 {QStringLiteral("type"), QStringLiteral("text")},
                 {QStringLiteral("text"), text},
             },
         }},
        {QStringLiteral("structuredContent"),
         QJsonObject{
             {QStringLiteral("error"),
              QJsonObject{
                  {QStringLiteral("code"), code},
                  {QStringLiteral("message"), message},
                  {QStringLiteral("details"), details},
              }},
         }},
    };
}

} // namespace zinc::mcp
