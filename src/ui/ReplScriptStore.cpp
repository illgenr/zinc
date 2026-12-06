#include "ui/ReplScriptStore.hpp"

#include "ui/DataStore.hpp"
#include "ui/ReplScriptMarkdown.hpp"

#include <QCoreApplication>

#include <algorithm>

namespace zinc::ui::repl_script_store {
namespace {


QVariantMap failure(const QString& error) {
    return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), error}};
}

bool isScriptPage(const QVariantMap& page, const QString& notebookId) {
    return !page.isEmpty() && !notebookId.isEmpty()
        && page.value(QStringLiteral("notebookId")).toString() == notebookId;
}

// The script page called `name` (case-insensitive), or an empty ID.
QString pageIdNamed(DataStore& store, const QString& notebookId, const QString& name) {
    for (const auto& entry : store.getPagesForNotebook(notebookId)) {
        const auto page = entry.toMap();
        if (page.value(QStringLiteral("title")).toString().compare(name, Qt::CaseInsensitive) == 0) {
            return page.value(QStringLiteral("pageId")).toString();
        }
    }
    return {};
}

}  // namespace

QString normalizeScriptName(const QString& name) {
    return name.simplified().left(kMaxScriptNameLength).trimmed();
}

QVariantList listScripts(DataStore& store) {
    QVariantList out;
    const auto notebookId = store.scriptsNotebookId();
    if (notebookId.isEmpty()) return out;
    for (const auto& entry : store.getPagesForNotebook(notebookId)) {
        const auto summary = entry.toMap();
        const auto pageId = summary.value(QStringLiteral("pageId")).toString();
        const auto page = store.getPage(pageId);
        const auto doc = parseReplScriptMarkdown(page.value(QStringLiteral("contentMarkdown")).toString());
        out.append(QVariantMap{{QStringLiteral("pageId"), pageId},
                               {QStringLiteral("name"), summary.value(QStringLiteral("title"))},
                               {QStringLiteral("fence"), doc.fence},
                               {QStringLiteral("updatedAt"), page.value(QStringLiteral("updatedAt"))}});
    }
    std::sort(out.begin(), out.end(), [](const QVariant& a, const QVariant& b) {
        return a.toMap().value(QStringLiteral("name")).toString().compare(
                   b.toMap().value(QStringLiteral("name")).toString(), Qt::CaseInsensitive) < 0;
    });
    return out;
}

QVariantMap saveScript(DataStore& store, const QString& rawName, const QString& fence, const QString& text,
                       const QString& replacePageId) {
    const auto name = normalizeScriptName(rawName);
    if (name.isEmpty()) return failure(QCoreApplication::translate("SchemeReplController", "Enter a name for the script."));

    auto notebookId = store.scriptsNotebookId();
    QString target;
    if (!replacePageId.isEmpty()) {
        if (!isScriptPage(store.getPage(replacePageId), notebookId)) {
            auto result = failure(QCoreApplication::translate("SchemeReplController", "The saved script no longer exists."));
            result.insert(QStringLiteral("missing"), true);
            return result;
        }
        target = replacePageId;
    } else if (!notebookId.isEmpty()) {
        const auto existing = pageIdNamed(store, notebookId, name);
        if (!existing.isEmpty()) {
            auto result = failure(QCoreApplication::translate("SchemeReplController", "A script with this name already exists."));
            result.insert(QStringLiteral("exists"), true);
            result.insert(QStringLiteral("pageId"), existing);
            result.insert(QStringLiteral("name"), name);
            return result;
        }
    }

    const auto markdown = buildReplScriptMarkdown(fence, text);
    if (target.isEmpty()) {
        notebookId = store.ensureScriptsNotebook();
        if (notebookId.isEmpty()) return failure(QCoreApplication::translate("SchemeReplController", "Could not create the Scripts notebook."));
        target = store.createPage(name, QString(), notebookId, 0, store.getPagesForNotebook(notebookId).size());
        if (target.isEmpty()) return failure(QCoreApplication::translate("SchemeReplController", "Could not create the script."));
    }
    if (!store.savePageContentMarkdown(target, markdown)) return failure(QCoreApplication::translate("SchemeReplController", "Could not save the script."));
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("pageId"), target},
            {QStringLiteral("name"), store.getPage(target).value(QStringLiteral("title")).toString()},
            {QStringLiteral("error"), QString()}};
}

QVariantMap loadScript(DataStore& store, const QString& pageId) {
    const auto page = store.getPage(pageId);
    if (!isScriptPage(page, store.scriptsNotebookId())) return failure(QCoreApplication::translate("SchemeReplController", "The saved script no longer exists."));
    const auto doc = parseReplScriptMarkdown(page.value(QStringLiteral("contentMarkdown")).toString());
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("pageId"), pageId},
            {QStringLiteral("name"), page.value(QStringLiteral("title")).toString()},
            {QStringLiteral("fence"), doc.fence},
            {QStringLiteral("text"), doc.text},
            {QStringLiteral("error"), QString()}};
}

QVariantMap deleteScript(DataStore& store, const QString& pageId) {
    if (!isScriptPage(store.getPage(pageId), store.scriptsNotebookId())) {
        return failure(QCoreApplication::translate("SchemeReplController", "The saved script no longer exists."));
    }
    store.deletePage(pageId);
    if (!store.getPage(pageId).isEmpty()) return failure(QCoreApplication::translate("SchemeReplController", "Could not delete the script."));
    return {{QStringLiteral("ok"), true}, {QStringLiteral("error"), QString()}};
}

}  // namespace zinc::ui::repl_script_store
