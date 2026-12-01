#include "ui/cli/mutations.hpp"

#include "application/Operations.hpp"
#include "ui/DataStore.hpp"
#include "ui/application/DataStoreServices.hpp"

// The legacy mutation commands are adapters over the application service (src/application/): the
// service owns validation and effects, this layer keeps the historical Result<> shape and messages.

namespace zinc::ui {

namespace {

template <typename T>
Result<T> to_legacy(application::ApiResult<T> result) {
    if (result.is_err()) {
        return Result<T>::err(Error{result.unwrap_err().message.toStdString()});
    }
    return Result<T>::ok(std::move(result).unwrap());
}

Result<void> discard_value(application::ApiResult<QString> result) {
    if (result.is_err()) {
        return Result<void>::err(Error{result.unwrap_err().message.toStdString()});
    }
    return Result<void>::ok();
}

} // namespace

Result<QString> create_notebook(DataStore& store, const CreateNotebookOptions& options) {
    const DataStoreServices services(store);
    return to_legacy(application::notebooksCreate(services.legacyContext(), options.name));
}

Result<void> delete_notebook(DataStore& store, const DeleteNotebookOptions& options) {
    const DataStoreServices services(store);
    return discard_value(application::notebooksDelete(services.legacyContext(), options.notebookId, options.deletePages));
}

Result<QString> create_page(DataStore& store, const CreatePageOptions& options) {
    const DataStoreServices services(store);
    return to_legacy(application::pagesCreate(
        services.legacyContext(),
        application::CreatePageArgs{options.title, options.notebookId, options.loose, options.parentPageId}));
}

Result<void> delete_page(DataStore& store, const DeletePageOptions& options) {
    const DataStoreServices services(store);
    return discard_value(application::pagesDelete(services.legacyContext(), options.pageId));
}

} // namespace zinc::ui
