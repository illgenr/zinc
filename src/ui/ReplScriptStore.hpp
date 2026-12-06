#pragma once

#include <QString>
#include <QVariantList>
#include <QVariantMap>

namespace zinc::ui {

class DataStore;

// Saved REPL scripts: pages of the built-in "Scripts" notebook (DataStore::ensureScriptsNotebook),
// each holding one fenced code block (ReplScriptMarkdown.hpp). All of it goes through DataStore's
// page APIs, so open editors refresh (pageContentChanged), history is kept, sync works and a
// deleted script moves to the trash. Nothing here runs script code.
namespace repl_script_store {

constexpr int kMaxScriptNameLength = 120;

// [{pageId, name, fence, updatedAt}] sorted by name (case-insensitive). Empty without the notebook.
QVariantList listScripts(DataStore& store);

// Saves `text` as the script `name` for the cell `fence`. {ok, pageId, name, error, exists, missing}.
// - No script of that name and no replacePageId: creates the page (and the notebook).
// - A script of that name that is not `replacePageId`: fails with exists = true and its pageId
//   (the caller asks the user, then calls again with replacePageId set to it).
// - replacePageId naming a script page: overwrites that page's content (its title is kept).
// - replacePageId naming a page that is gone (trashed, deleted): fails with missing = true.
QVariantMap saveScript(DataStore& store, const QString& name, const QString& fence, const QString& text,
                       const QString& replacePageId = {});

// {ok, pageId, name, fence, text, error}. Only pages of the Scripts notebook load. Markdown with no
// fenced block loads whole, with an empty fence.
QVariantMap loadScript(DataStore& store, const QString& pageId);

// Moves the script's page to the trash. {ok, error}. Only pages of the Scripts notebook.
QVariantMap deleteScript(DataStore& store, const QString& pageId);

// The name as saved: trimmed, whitespace runs inside collapsed, empty when not usable.
QString normalizeScriptName(const QString& name);

}  // namespace repl_script_store
}  // namespace zinc::ui
