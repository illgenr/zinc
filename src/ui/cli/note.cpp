#include "ui/cli/note.hpp"

#include "application/Operations.hpp"
#include "ui/Cmark.hpp"
#include "ui/DataStore.hpp"
#include "ui/application/DataStoreServices.hpp"

namespace zinc::ui {

namespace {

[[nodiscard]] QString ensure_trailing_newline(QString text) {
    if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n'))) {
        text += QLatin1Char('\n');
    }
    return text;
}

} // namespace

// Page resolution and the read go through the application service (`pages.get`); rendering stays here.
Result<QString> render_note(DataStore& store, const NoteOptions& options) {
    const DataStoreServices services(store);
    const auto page = application::pagesGet(services.legacyContext(), application::PageSelector{options.pageId, options.name});
    if (page.is_err()) {
        return Result<QString>::err(Error{page.unwrap_err().message.toStdString()});
    }
    const auto& value = page.unwrap();
    // Historical quirk: a file page row carries no `contentMarkdown`, so the CLI printed nothing for it.
    const auto markdown = value.page.record.kind == application::PageKind::File ? QString() : value.markdown;
    if (!options.html) {
        return Result<QString>::ok(ensure_trailing_newline(markdown));
    }
    const Cmark cmark;
    return Result<QString>::ok(ensure_trailing_newline(cmark.toHtml(markdown)));
}

} // namespace zinc::ui
