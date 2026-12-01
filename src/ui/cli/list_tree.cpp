#include "ui/cli/list_tree.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QVariantMap>

#include "application/Operations.hpp"
#include "ui/DataStore.hpp"
#include "ui/application/DataStoreServices.hpp"

namespace zinc::ui {

namespace {

using application::TreeNode;
using application::TreeResult;

[[nodiscard]] QString render_id_suffix(const QString& id, bool includeIds) {
    return includeIds ? (QStringLiteral(" (") + id + QStringLiteral(")")) : QString{};
}

void render_nodes(QStringList& out, const QList<TreeNode>& nodes, int depth, bool includeIds) {
    for (const auto& node : nodes) {
        out.append(QString(depth * 2, QLatin1Char(' ')) + QStringLiteral("- ") + node.title
                   + render_id_suffix(node.pageId, includeIds));
        render_nodes(out, node.children, depth + 1, includeIds);
    }
}

[[nodiscard]] QJsonArray nodes_to_json(const QList<TreeNode>& nodes, bool includeIds) {
    QJsonArray out;
    for (const auto& node : nodes) {
        QJsonObject obj;
        if (includeIds) {
            obj.insert(QStringLiteral("pageId"), node.pageId);
        }
        obj.insert(QStringLiteral("title"), node.title);
        obj.insert(QStringLiteral("children"), nodes_to_json(node.children, includeIds));
        out.append(obj);
    }
    return out;
}

[[nodiscard]] QList<application::NotebookRow> to_notebook_rows(const QVariantList& notebooks) {
    QList<application::NotebookRow> out;
    for (const auto& entry : notebooks) {
        const auto m = entry.toMap();
        out.append({m.value(QStringLiteral("notebookId")).toString(), m.value(QStringLiteral("name")).toString()});
    }
    return out;
}

[[nodiscard]] QList<application::PageRow> to_page_rows(const QVariantList& pages) {
    QList<application::PageRow> out;
    for (const auto& entry : pages) {
        const auto m = entry.toMap();
        application::PageRow row;
        row.pageId = m.value(QStringLiteral("pageId")).toString();
        row.notebookId = m.value(QStringLiteral("notebookId")).toString();
        row.title = m.value(QStringLiteral("title")).toString();
        row.parentId = m.value(QStringLiteral("parentId")).toString();
        out.append(std::move(row));
    }
    return out;
}

} // namespace

QString format_tree(const application::TreeResult& tree, const ListTreeOptions& options) {
    QStringList out;
    for (const auto& notebook : tree.notebooks) {
        out.append(notebook.name + render_id_suffix(notebook.notebookId, options.includeIds));
        render_nodes(out, notebook.pages, 1, options.includeIds);
    }
    if (tree.loose) {
        out.append(QStringLiteral("Loose Notes"));
        render_nodes(out, *tree.loose, 1, options.includeIds);
    }
    if (out.isEmpty()) {
        return {};
    }
    return out.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QString format_tree_json(const application::TreeResult& tree, const ListTreeOptions& options) {
    QJsonArray notebooksJson;
    for (const auto& notebook : tree.notebooks) {
        QJsonObject notebookObj;
        if (options.includeIds) {
            notebookObj.insert(QStringLiteral("notebookId"), notebook.notebookId);
        }
        notebookObj.insert(QStringLiteral("name"), notebook.name);
        notebookObj.insert(QStringLiteral("pages"), nodes_to_json(notebook.pages, options.includeIds));
        notebooksJson.append(notebookObj);
    }

    QJsonObject root;
    root.insert(QStringLiteral("notebooks"), notebooksJson);
    if (tree.loose) {
        root.insert(QStringLiteral("looseNotes"),
                    QJsonObject{{QStringLiteral("pages"), nodes_to_json(*tree.loose, options.includeIds)}});
    }
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact)) + QLatin1Char('\n');
}

QString format_notebook_page_tree(const QVariantList& notebooks,
                                 const QVariantList& pages,
                                 const ListTreeOptions& options) {
    return format_tree(application::buildTree(to_notebook_rows(notebooks), to_page_rows(pages), options.includeLooseNotes), options);
}

QString format_notebook_page_tree_json(const QVariantList& notebooks,
                                      const QVariantList& pages,
                                      const ListTreeOptions& options) {
    return format_tree_json(application::buildTree(to_notebook_rows(notebooks), to_page_rows(pages), options.includeLooseNotes), options);
}

Result<QString> list_workspace_tree(DataStore& store, const ListTreeOptions& options, bool json) {
    const DataStoreServices services(store);
    const auto tree = application::treeGet(services.legacyContext(), application::TreeGetArgs{options.includeLooseNotes});
    if (tree.is_err()) {
        return Result<QString>::err(Error{tree.unwrap_err().message.toStdString()});
    }
    return Result<QString>::ok(json ? format_tree_json(tree.unwrap(), options) : format_tree(tree.unwrap(), options));
}

} // namespace zinc::ui
