#pragma once

#include <QString>
#include <QVariantList>

#include "application/Operations.hpp"
#include "core/result.hpp"

namespace zinc::ui {

struct ListTreeOptions {
    bool includeIds = false;
    bool includeLooseNotes = true;
};

// Pure-ish formatter: consumes notebook + page rows (as returned by DataStore) and returns a stable tree.
[[nodiscard]] QString format_notebook_page_tree(const QVariantList& notebooks,
                                                const QVariantList& pages,
                                                const ListTreeOptions& options = {});

// JSON output:
// {
//   "notebooks": [{ "notebookId"?, "name", "pages": [ ... ] }],
//   "looseNotes"?: { "pages": [ ... ] }
// }
[[nodiscard]] QString format_notebook_page_tree_json(const QVariantList& notebooks,
                                                     const QVariantList& pages,
                                                     const ListTreeOptions& options = {});

class DataStore;

// Formatters over the service's tree (`tree.get`). The row-based functions above build the same tree.
[[nodiscard]] QString format_tree(const application::TreeResult& tree, const ListTreeOptions& options = {});
[[nodiscard]] QString format_tree_json(const application::TreeResult& tree, const ListTreeOptions& options = {});

// `zinc list`: reads the tree through the application service and formats it (text or JSON).
[[nodiscard]] Result<QString> list_workspace_tree(DataStore& store, const ListTreeOptions& options, bool json);

} // namespace zinc::ui
