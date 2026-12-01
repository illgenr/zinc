#include "ui/application/DataStoreServices.hpp"

#include <QJsonObject>
#include <QUuid>
#include <QVariantMap>

#include "application/BlockHandle.hpp"
#include "application/DocumentTransform.hpp"
#include "application/Revision.hpp"
#include "ui/application/LiveDocumentAdapter.hpp"
#include "ui/application/LiveDocumentRegistry.hpp"
#include "ui/application/MarkdownSplice.hpp"
#include "ui/Cmark.hpp"
#include "ui/DataStore.hpp"

#ifndef ZINC_APP_VERSION
#define ZINC_APP_VERSION "0.0.0"
#endif

namespace zinc::ui {

using namespace application;

namespace {

QString kindReason(PageKind kind, bool readOnly) {
    if (kind == PageKind::BuiltIn) return QStringLiteral("built-in");
    if (kind == PageKind::File) return QStringLiteral("file-page");
    return readOnly ? QStringLiteral("shared-view") : QString();
}

class HeadlessDocumentAdapter final : public DocumentAdapter {
public:
    HeadlessDocumentAdapter(DataStore& store, QString pageId) : store_(store), pageId_(std::move(pageId)) {}

    QString pageId() const override { return pageId_; }

    ApiResult<DocumentSnapshot> read() override {
        if (store_.getPage(pageId_).isEmpty()) return notFound<DocumentSnapshot>();
        const auto markdown = store_.getPageContentMarkdown(pageId_);
        return ApiResult<DocumentSnapshot>::ok(DocumentSnapshot{markdown, revisionFor(pageId_, markdown), false, QStringLiteral("saved")});
    }

    ApiResult<EditOutcome> apply(const EditPlan& plan, const Precondition& precondition, const ApplyOptions&) override {
        // No editor holds this page (the factory checked): nothing may register while this edit runs.
        const auto claim = LiveDocumentRegistry::instance().claimHeadless(pageId_);
        if (plan.kind == EditPlan::Kind::InsertBlocksAfterOrigin) return insertAfterHandle(plan, precondition);
        const auto page = store_.getPage(pageId_);
        if (page.isEmpty()) return notFound<EditOutcome>();
        DataStoreWorkspace workspace(store_);
        const auto record = workspace.page(pageId_);
        if (record && (record->kind != PageKind::Note || record->row.readOnly)) {
            return fail<EditOutcome>(ErrorCode::ReadOnly, QStringLiteral("The page is read-only"), // i18n-ignore: API protocol text stays English
                                     QJsonObject{{QStringLiteral("pageId"), pageId_},
                                                 {QStringLiteral("reason"), record->readOnlyReason.isEmpty() ? QStringLiteral("read-only") : record->readOnlyReason}});
        }
        const auto current = revisionFor(pageId_, store_.getPageContentMarkdown(pageId_));
        if (precondition.expectedRevision && *precondition.expectedRevision != current) {
            return fail<EditOutcome>(ErrorCode::StaleTarget, QStringLiteral("The page changed since the expected revision"), // i18n-ignore: API protocol text stays English
                                     QJsonObject{{QStringLiteral("reason"), QStringLiteral("revision-changed")},
                                                 {QStringLiteral("expectedRevision"), *precondition.expectedRevision},
                                                 {QStringLiteral("currentRevision"), current}});
        }
        if (!store_.savePageContentMarkdown(pageId_, plan.markdown)) {
            return fail<EditOutcome>(ErrorCode::SaveFailed, QStringLiteral("Saving the page failed"), // i18n-ignore: API protocol text stays English
                                     QJsonObject{{QStringLiteral("stage"), QStringLiteral("save")}});
        }
        if (store_.getPageContentMarkdown(pageId_) != plan.markdown) {
            return fail<EditOutcome>(ErrorCode::SaveFailed, QStringLiteral("The saved page does not match the edit"), // i18n-ignore: API protocol text stays English
                                     QJsonObject{{QStringLiteral("stage"), QStringLiteral("verify")}});
        }
        return ApiResult<EditOutcome>::ok(EditOutcome{revisionFor(pageId_, plan.markdown), QStringLiteral("persisted"), {}});
    }

private:
    // blocks.insert on a closed page: the target is a positional handle valid for one exact saved text.
    ApiResult<EditOutcome> insertAfterHandle(const EditPlan& plan, const Precondition& precondition) {
        if (const auto invalid = validateInsertBlocks(plan.blocks)) return ApiResult<EditOutcome>::err(*invalid);
        const auto page = store_.getPage(pageId_);
        if (page.isEmpty()) return notFound<EditOutcome>();
        DataStoreWorkspace workspace(store_);
        const auto record = workspace.page(pageId_);
        if (record && (record->kind != PageKind::Note || record->row.readOnly)) {
            return fail<EditOutcome>(ErrorCode::ReadOnly, QStringLiteral("The page is read-only"), // i18n-ignore: API protocol text stays English
                                     QJsonObject{{QStringLiteral("pageId"), pageId_},
                                                 {QStringLiteral("reason"), record->readOnlyReason.isEmpty() ? QStringLiteral("read-only") : record->readOnlyReason}});
        }
        const auto handle = decodeBlockHandle(precondition.origin.value(QStringLiteral("blockHandle")).toString());
        if (!handle) {
            return fail<EditOutcome>(ErrorCode::InvalidArguments, QStringLiteral("The block handle is not valid"), // i18n-ignore: API protocol text stays English
                                     QJsonObject{{QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
        }
        const auto stale = [&](const QString& reason, QJsonObject extra = {}) {
            extra.insert(QStringLiteral("reason"), reason);
            return fail<EditOutcome>(ErrorCode::StaleTarget, QStringLiteral("The target block is no longer valid"), extra); // i18n-ignore: API protocol text stays English
        };
        // A live handle names an editor that is gone (no editor holds the page), never a block here.
        if (handle->kind != BlockHandle::Kind::Headless) return stale(QStringLiteral("page-closed"));
        const auto markdown = store_.getPageContentMarkdown(pageId_);
        const auto current = revisionFor(pageId_, markdown);
        if (handle->revision != current) return stale(QStringLiteral("revision-changed"), QJsonObject{{QStringLiteral("currentRevision"), current}});
        if (precondition.expectedRevision && *precondition.expectedRevision != current) {
            return stale(QStringLiteral("revision-changed"), QJsonObject{{QStringLiteral("expectedRevision"), *precondition.expectedRevision},
                                                                         {QStringLiteral("currentRevision"), current}});
        }
        const auto planned = planMarkdownInsert(markdown, handle->ordinal, plan.blocks);
        if (planned.is_err()) return ApiResult<EditOutcome>::err(planned.unwrap_err());
        const auto& edit = planned.unwrap();
        if (!store_.savePageContentMarkdown(pageId_, edit.newMarkdown)) {
            return fail<EditOutcome>(ErrorCode::SaveFailed, QStringLiteral("Saving the page failed"), // i18n-ignore: API protocol text stays English
                                     QJsonObject{{QStringLiteral("stage"), QStringLiteral("save")}});
        }
        if (store_.getPageContentMarkdown(pageId_) != edit.newMarkdown) {
            return fail<EditOutcome>(ErrorCode::SaveFailed, QStringLiteral("The saved page does not match the edit"), // i18n-ignore: API protocol text stays English
                                     QJsonObject{{QStringLiteral("stage"), QStringLiteral("verify")}});
        }
        EditOutcome outcome;
        outcome.revision = revisionFor(pageId_, edit.newMarkdown);
        outcome.durability = QStringLiteral("persisted");
        for (int i = 0; i < plan.blocks.size(); ++i) {
            BlockHandle h;
            h.kind = BlockHandle::Kind::Headless;
            h.revision = outcome.revision;
            h.ordinal = edit.firstNewOrdinal + i;
            outcome.inserted.append(InsertedBlock{encodeBlockHandle(h), plan.blocks.at(i).type});
        }
        return ApiResult<EditOutcome>::ok(std::move(outcome));
    }

    template <typename T>
    ApiResult<T> notFound() const {
        return fail<T>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId_, // i18n-ignore: API protocol text stays English
                       QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId_}});
    }

    DataStore& store_;
    QString pageId_;
};

} // namespace

QString DataStoreWorkspace::token() const {
    const auto id = store_.workspaceStorageId();
    return id.isEmpty() ? QStringLiteral("compatibility") : id;
}

QList<NotebookRow> DataStoreWorkspace::notebooks() {
    QList<NotebookRow> out;
    for (const auto& entry : store_.getAllNotebooks()) {
        const auto m = entry.toMap();
        out.append(NotebookRow{m.value(QStringLiteral("notebookId")).toString(), m.value(QStringLiteral("name")).toString()});
    }
    return out;
}

QList<PageRow> DataStoreWorkspace::pages() {
    QList<PageRow> out;
    for (const auto& entry : store_.getAllPages()) {
        const auto m = entry.toMap();
        PageRow row;
        row.pageId = m.value(QStringLiteral("pageId")).toString();
        row.notebookId = m.value(QStringLiteral("notebookId")).toString();
        row.title = m.value(QStringLiteral("title")).toString();
        row.parentId = m.value(QStringLiteral("parentId")).toString();
        row.icon = m.value(QStringLiteral("icon")).toString();
        row.readOnly = store_.isBuiltInPage(row.pageId);
        out.append(std::move(row));
    }
    return out;
}

std::optional<PageRecord> DataStoreWorkspace::page(const QString& pageId) {
    const auto m = store_.getPage(pageId);
    if (m.isEmpty()) return std::nullopt;
    PageRecord rec;
    rec.row.pageId = m.value(QStringLiteral("pageId")).toString();
    rec.row.notebookId = m.value(QStringLiteral("notebookId")).toString();
    rec.row.title = m.value(QStringLiteral("title")).toString();
    rec.row.parentId = m.value(QStringLiteral("parentId")).toString();
    rec.row.icon = m.value(QStringLiteral("icon")).toString();
    rec.depth = m.value(QStringLiteral("depth")).toInt();
    rec.sortOrder = m.value(QStringLiteral("sortOrder")).toInt();
    rec.createdAt = m.value(QStringLiteral("createdAt")).toString();
    rec.updatedAt = m.value(QStringLiteral("updatedAt")).toString();
    rec.kind = store_.isBuiltInPage(rec.row.pageId) ? PageKind::BuiltIn
        : store_.isFilePageId(rec.row.pageId)       ? PageKind::File
                                                    : PageKind::Note;
    // File pages are readable and read-only through the API (docs/application-api.md section 12).
    rec.row.readOnly = rec.kind != PageKind::Note || m.value(QStringLiteral("isReadOnly")).toBool();
    rec.readOnlyReason = kindReason(rec.kind, rec.row.readOnly);
    return rec;
}

bool DataStoreWorkspace::notebookExists(const QString& notebookId) {
    return !store_.getNotebook(notebookId).isEmpty();
}

QString DataStoreWorkspace::createNotebook(const QString& name) {
    return store_.createNotebook(name);
}

void DataStoreWorkspace::deleteNotebook(const QString& notebookId, bool deletePages) {
    store_.deleteNotebook(notebookId, deletePages);
}

void DataStoreWorkspace::savePage(const NewPageRow& row) {
    // A null QString would bind as SQL NULL (notebook_id and parent_id are NOT NULL): keep empty, not null.
    const auto nonNull = [](const QString& s) { return s.isNull() ? QStringLiteral("") : s; };
    QVariantMap page;
    page.insert(QStringLiteral("pageId"), row.pageId);
    page.insert(QStringLiteral("title"), row.title);
    page.insert(QStringLiteral("parentId"), nonNull(row.parentId));
    page.insert(QStringLiteral("depth"), row.depth);
    page.insert(QStringLiteral("sortOrder"), 0);
    page.insert(QStringLiteral("contentMarkdown"), QStringLiteral(""));
    if (row.includeNotebookId) page.insert(QStringLiteral("notebookId"), nonNull(row.notebookId));
    store_.savePage(page);
}

void DataStoreWorkspace::deletePage(const QString& pageId) {
    store_.deletePage(pageId);
}

ApiResult<std::unique_ptr<DocumentAdapter>> HeadlessDocumentAdapterFactory::adapterFor(const QString& pageId, DocumentIntent) {
    if (store_.getPage(pageId).isEmpty()) {
        return fail<std::unique_ptr<DocumentAdapter>>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId, // i18n-ignore: API protocol text stays English
                                                      QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    }
    return ApiResult<std::unique_ptr<DocumentAdapter>>::ok(std::make_unique<HeadlessDocumentAdapter>(store_, pageId));
}

DataStoreServices::DataStoreServices(DataStore& store, LiveDocumentRegistry* registry)
    : store_(store), workspace_(store), documents_(store) {
    if (registry) live_ = std::make_unique<LiveDocumentAdapterFactory>(*registry, documents_);
}

DataStoreServices::~DataStoreServices() = default;

ExecutionContext DataStoreServices::context(bool unbounded) const {
    ExecutionContext ctx;
    ctx.services.workspace = &workspace_;
    ctx.services.documents = live_ ? static_cast<DocumentAdapterFactory*>(live_.get()) : &documents_;
    if (live_) {
        ctx.services.mode = QStringLiteral("live");
        ctx.services.hasUi = true;
    }
    ctx.services.markdownToHtml = [](const QString& markdown) {
        const Cmark cmark;
        return cmark.toHtml(markdown);
    };
    ctx.services.applicationVersion = QStringLiteral(ZINC_APP_VERSION);
    ctx.capabilities = capability::trustedLocalUser();
    ctx.unbounded = unbounded;
    return ctx;
}

ExecutionContext unavailableContext(const QString& reason, const QString& message) {
    ExecutionContext ctx;
    ctx.services.applicationVersion = QStringLiteral(ZINC_APP_VERSION);
    ctx.services.unavailableReason = reason;
    ctx.services.unavailableMessage = message;
    ctx.capabilities = capability::trustedLocalUser();
    return ctx;
}

} // namespace zinc::ui
