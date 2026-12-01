#pragma once

// The six legacy CLI commands routed through the application API (docs/application-api.md section
// 8a). Each function asks routeRequest() which process executes the command:
//  - the GUI instance that owns the storage: the command runs there (live documents included) and the
//    result is formatted here, byte for byte like the local path;
//  - nobody: `Local`, with the ownership claim held in `claim` while the caller runs its historical
//    code against its own DataStore;
//  - an owner that does not answer, or a claim held by a process that never serves: `Done` with exit
//    status 1 and the workspace-unavailable text on stderr. The legacy code never writes in that case.

#include <QString>

#include <memory>

#include "ui/application/OwnershipClaim.hpp"
#include "ui/cli/list_tree.hpp"
#include "ui/cli/mutations.hpp"
#include "ui/cli/note.hpp"

namespace zinc::ui {

struct LegacyRoute {
    enum class Kind { Local, Done };
    Kind kind = Kind::Local;
    int exitCode = 0;
    QString out;  // Done: text for stdout
    QString err;  // Done: text for stderr
    std::unique_ptr<OwnershipClaim> claim;  // Local: keep alive while the store is used
};

[[nodiscard]] LegacyRoute legacy_list(const ListTreeOptions& options, bool json);
[[nodiscard]] LegacyRoute legacy_note(const NoteOptions& options);
[[nodiscard]] LegacyRoute legacy_notebook_create(const CreateNotebookOptions& options, bool json);
[[nodiscard]] LegacyRoute legacy_notebook_delete(const DeleteNotebookOptions& options, bool json);
[[nodiscard]] LegacyRoute legacy_page_create(const CreatePageOptions& options, bool json);
[[nodiscard]] LegacyRoute legacy_page_delete(const DeletePageOptions& options, bool json);

} // namespace zinc::ui
