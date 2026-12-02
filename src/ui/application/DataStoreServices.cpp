#include "ui/application/DataStoreServices.hpp"

#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QStringList>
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
#include "ui/MarkdownBlocks.hpp"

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

    ApiResult<DocumentBlocks> listBlocks() override {
        if (store_.getPage(pageId_).isEmpty()) return notFound<DocumentBlocks>();
        const auto markdown = store_.getPageContentMarkdown(pageId_);
        const auto rev = revisionFor(pageId_, markdown);
        const auto parsed = MarkdownBlocks().parseWithSpans(markdown);
        QList<BlockItem> items;
        items.reserve(parsed.size());
        for (int i = 0; i < parsed.size(); ++i) {
            BlockHandle h;
            h.kind = BlockHandle::Kind::Headless;
            h.revision = rev;
            h.ordinal = i;
            items.append(blockItemFromMap(parsed.at(i).toMap(), encodeBlockHandle(h)));
        }
        return ApiResult<DocumentBlocks>::ok(DocumentBlocks{rev, std::move(items)});
    }

    ApiResult<EditOutcome> apply(const EditPlan& plan, const Precondition& precondition, const ApplyOptions&) override {
        // No editor holds this page (the factory checked): nothing may register while this edit runs.
        const auto claim = LiveDocumentRegistry::instance().claimHeadless(pageId_);
        if (plan.kind == EditPlan::Kind::InsertBlocksAfterOrigin) return insertAfterHandle(plan, precondition);
        if (plan.kind == EditPlan::Kind::UpdateBlock || plan.kind == EditPlan::Kind::DeleteBlock || plan.kind == EditPlan::Kind::MoveBlock) {
            return editBlockHeadless(plan, precondition);
        }
        if (plan.kind == EditPlan::Kind::BatchEdit) {
            return editBatchHeadless(plan, precondition);
        }
        if (plan.kind == EditPlan::Kind::ReplaceSelection) {
            return fail<EditOutcome>(ErrorCode::UnsupportedOperation, QStringLiteral("Replacing a selection requires an open editor"), // i18n-ignore: API protocol text stays English
                                     QJsonObject{{QStringLiteral("reason"), QStringLiteral("no-live-editor")}});
        }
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

    ApiResult<EditOutcome> editBlockHeadless(const EditPlan& plan, const Precondition& precondition) {
        if (plan.kind == EditPlan::Kind::UpdateBlock) {
            if (const auto invalid = validateBlock(plan.block)) return ApiResult<EditOutcome>::err(*invalid);
        }
        const auto page = store_.getPage(pageId_);
        if (page.isEmpty()) return notFound<EditOutcome>();
        DataStoreWorkspace workspace(store_);
        const auto record = workspace.page(pageId_);
        if (record && (record->kind != PageKind::Note || record->row.readOnly)) {
            return fail<EditOutcome>(ErrorCode::ReadOnly, QStringLiteral("The page is read-only"), // i18n-ignore: API protocol text stays English
                                     QJsonObject{{QStringLiteral("pageId"), pageId_},
                                                 {QStringLiteral("reason"), record->readOnlyReason.isEmpty() ? QStringLiteral("read-only") : record->readOnlyReason}});
        }
        const auto stale = [&](const QString& reason, QJsonObject extra = {}) {
            extra.insert(QStringLiteral("reason"), reason);
            return fail<EditOutcome>(ErrorCode::StaleTarget, QStringLiteral("The target block is no longer valid"), extra); // i18n-ignore: API protocol text stays English
        };
        const auto handle = decodeBlockHandle(precondition.origin.value(QStringLiteral("blockHandle")).toString());
        if (!handle) {
            return fail<EditOutcome>(ErrorCode::InvalidArguments, QStringLiteral("The block handle is not valid"), // i18n-ignore: API protocol text stays English
                                     QJsonObject{{QStringLiteral("path"), QStringLiteral("params.handle")}, {QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
        }
        if (handle->kind != BlockHandle::Kind::Headless) return stale(QStringLiteral("page-closed"));

        std::optional<BlockHandle> targetHandle;
        if (plan.kind == EditPlan::Kind::MoveBlock) {
            targetHandle = decodeBlockHandle(plan.targetHandle);
            if (!targetHandle) {
                return fail<EditOutcome>(ErrorCode::InvalidArguments, QStringLiteral("The target block handle is not valid"), // i18n-ignore: API protocol text stays English
                                         QJsonObject{{QStringLiteral("path"), QStringLiteral("params.targetHandle")}, {QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
            }
            if (targetHandle->kind != BlockHandle::Kind::Headless) return stale(QStringLiteral("page-closed"));
        }

        const auto markdown = store_.getPageContentMarkdown(pageId_);
        const auto current = revisionFor(pageId_, markdown);
        if (handle->revision != current || (targetHandle && targetHandle->revision != current)) {
            return stale(QStringLiteral("revision-changed"), QJsonObject{{QStringLiteral("currentRevision"), current}});
        }
        if (precondition.expectedRevision && *precondition.expectedRevision != current) {
            return stale(QStringLiteral("revision-changed"), QJsonObject{{QStringLiteral("expectedRevision"), *precondition.expectedRevision},
                                                                         {QStringLiteral("currentRevision"), current}});
        }

        ApiResult<MarkdownEditPlan> planned = plan.kind == EditPlan::Kind::UpdateBlock
            ? planMarkdownUpdate(markdown, handle->ordinal, plan.block)
            : plan.kind == EditPlan::Kind::DeleteBlock
                ? planMarkdownDelete(markdown, handle->ordinal)
                : planMarkdownMove(markdown, handle->ordinal, targetHandle->ordinal, plan.position == QLatin1String("before"));
        if (planned.is_err()) return ApiResult<EditOutcome>::err(planned.unwrap_err());
        const auto& edit = planned.unwrap();

        if (edit.newMarkdown != markdown) {
            if (!store_.savePageContentMarkdown(pageId_, edit.newMarkdown)) {
                return fail<EditOutcome>(ErrorCode::SaveFailed, QStringLiteral("Saving the page failed"), // i18n-ignore: API protocol text stays English
                                         QJsonObject{{QStringLiteral("stage"), QStringLiteral("save")}});
            }
            if (store_.getPageContentMarkdown(pageId_) != edit.newMarkdown) {
                return fail<EditOutcome>(ErrorCode::SaveFailed, QStringLiteral("The saved page does not match the edit"), // i18n-ignore: API protocol text stays English
                                         QJsonObject{{QStringLiteral("stage"), QStringLiteral("verify")}});
            }
        }
        EditOutcome outcome;
        outcome.revision = revisionFor(pageId_, edit.newMarkdown);
        outcome.durability = QStringLiteral("persisted");
        if (edit.resultOrdinal >= 0) {
            BlockHandle h;
            h.kind = BlockHandle::Kind::Headless;
            h.revision = outcome.revision;
            h.ordinal = edit.resultOrdinal;
            outcome.handle = encodeBlockHandle(h);
        }
        if (plan.kind == EditPlan::Kind::UpdateBlock) outcome.type = plan.block.type;
        return ApiResult<EditOutcome>::ok(std::move(outcome));
    }

    ApiResult<EditOutcome> editBatchHeadless(const EditPlan& plan, const Precondition& precondition) {
        if (const auto invalid = validateBatchSteps(plan.steps)) return ApiResult<EditOutcome>::err(*invalid);
        const auto page = store_.getPage(pageId_);
        if (page.isEmpty()) return notFound<EditOutcome>();
        DataStoreWorkspace workspace(store_);
        const auto record = workspace.page(pageId_);
        if (record && (record->kind != PageKind::Note || record->row.readOnly)) {
            return fail<EditOutcome>(ErrorCode::ReadOnly, QStringLiteral("The page is read-only"), // i18n-ignore: API protocol text stays English
                                     QJsonObject{{QStringLiteral("pageId"), pageId_},
                                                 {QStringLiteral("reason"), record->readOnlyReason.isEmpty() ? QStringLiteral("read-only") : record->readOnlyReason}});
        }
        const auto stale = [&](const QString& reason, QJsonObject extra = {}) {
            extra.insert(QStringLiteral("reason"), reason);
            return fail<EditOutcome>(ErrorCode::StaleTarget, QStringLiteral("The target block is no longer valid"), extra); // i18n-ignore: API protocol text stays English
        };

        const auto markdown = store_.getPageContentMarkdown(pageId_);
        const auto current = revisionFor(pageId_, markdown);
        if (precondition.expectedRevision && *precondition.expectedRevision != current) {
            return stale(QStringLiteral("revision-changed"), QJsonObject{{QStringLiteral("expectedRevision"), *precondition.expectedRevision},
                                                                         {QStringLiteral("currentRevision"), current}});
        }
        for (const auto& step : plan.steps) {
            const auto h = decodeBlockHandle(step.handle);
            if (!h) {
                return fail<EditOutcome>(ErrorCode::InvalidArguments, QStringLiteral("The block handle is not valid"), // i18n-ignore: API protocol text stays English
                                         QJsonObject{{QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
            }
            if (h->kind != BlockHandle::Kind::Headless) return stale(QStringLiteral("page-closed"));
            if (h->revision != current) return stale(QStringLiteral("revision-changed"), QJsonObject{{QStringLiteral("currentRevision"), current}});
            if (step.kind == DocumentEditStep::Kind::Move) {
                const auto th = decodeBlockHandle(step.targetHandle);
                if (!th) {
                    return fail<EditOutcome>(ErrorCode::InvalidArguments, QStringLiteral("The target block handle is not valid"), // i18n-ignore: API protocol text stays English
                                             QJsonObject{{QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
                }
                if (th->kind != BlockHandle::Kind::Headless) return stale(QStringLiteral("page-closed"));
                if (th->revision != current) return stale(QStringLiteral("revision-changed"), QJsonObject{{QStringLiteral("currentRevision"), current}});
            }
        }

        const auto planned = planMarkdownBatch(markdown, plan.steps);
        if (planned.is_err()) return ApiResult<EditOutcome>::err(planned.unwrap_err());
        const auto& edit = planned.unwrap();

        if (edit.newMarkdown != markdown) {
            if (!store_.savePageContentMarkdown(pageId_, edit.newMarkdown)) {
                return fail<EditOutcome>(ErrorCode::SaveFailed, QStringLiteral("Saving the page failed"), // i18n-ignore: API protocol text stays English
                                         QJsonObject{{QStringLiteral("stage"), QStringLiteral("save")}});
            }
            if (store_.getPageContentMarkdown(pageId_) != edit.newMarkdown) {
                return fail<EditOutcome>(ErrorCode::SaveFailed, QStringLiteral("The saved page does not match the edit"), // i18n-ignore: API protocol text stays English
                                         QJsonObject{{QStringLiteral("stage"), QStringLiteral("verify")}});
            }
        }

        EditOutcome outcome;
        outcome.revision = revisionFor(pageId_, edit.newMarkdown);
        outcome.durability = QStringLiteral("persisted");
        outcome.appliedCount = static_cast<int>(plan.steps.size());
        outcome.inserted.reserve(edit.insertedOrdinals.size());
        for (const auto& [ordinal, type] : edit.insertedOrdinals) {
            BlockHandle h;
            h.kind = BlockHandle::Kind::Headless;
            h.revision = outcome.revision;
            h.ordinal = ordinal;
            outcome.inserted.append(InsertedBlock{encodeBlockHandle(h), type});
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
        row.depth = m.value(QStringLiteral("depth")).toInt();
        row.kind = store_.isBuiltInPage(row.pageId) ? PageKind::BuiltIn
            : store_.isFilePageId(row.pageId)       ? PageKind::File
                                                    : PageKind::Note;
        row.readOnly = row.kind != PageKind::Note || m.value(QStringLiteral("isReadOnly")).toBool();
        row.createdAt = m.value(QStringLiteral("createdAt")).toString();
        row.updatedAt = m.value(QStringLiteral("updatedAt")).toString();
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

QList<SearchHit> DataStoreWorkspace::searchPages(const QString& query, int limit) {
    QList<SearchHit> out;
    const auto rows = store_.searchPages(query, limit);
    out.reserve(rows.size());
    for (const auto& entry : rows) {
        const auto m = entry.toMap();
        SearchHit hit;
        hit.pageId = m.value(QStringLiteral("pageId")).toString();
        hit.pageTitle = m.value(QStringLiteral("pageTitle")).toString();
        hit.blockIndex = m.value(QStringLiteral("blockIndex"), -1).toInt();
        hit.snippet = m.value(QStringLiteral("snippet")).toString();
        hit.rank = m.value(QStringLiteral("rank")).toDouble();
        out.append(std::move(hit));
    }
    return out;
}

QList<TrashedPageSummary> DataStoreWorkspace::trashedPages() {
    QList<TrashedPageSummary> out;
    const auto rows = store_.trashedPages();
    out.reserve(rows.size());
    for (const auto& entry : rows) {
        const auto m = entry.toMap();
        TrashedPageSummary item;
        item.pageId = m.value(QStringLiteral("pageId")).toString();
        item.title = m.value(QStringLiteral("title")).toString();
        item.icon = m.value(QStringLiteral("icon")).toString();
        item.notebookId = m.value(QStringLiteral("notebookId")).toString();
        item.parentId = m.value(QStringLiteral("parentId")).toString();
        item.trashedAt = m.value(QStringLiteral("trashedAt")).toString();
        item.pageCount = m.value(QStringLiteral("pageCount"), 1).toInt();
        out.append(std::move(item));
    }
    return out;
}

QString DataStoreWorkspace::createNotebook(const QString& name) {
    return store_.createNotebook(name);
}

bool DataStoreWorkspace::renameNotebook(const QString& notebookId, const QString& name) {
    return store_.renameNotebook(notebookId, name);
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

bool DataStoreWorkspace::renamePage(const QString& pageId, const QString& title) {
    return store_.renamePage(pageId, title);
}

bool DataStoreWorkspace::movePage(const QString& pageId, const QString& targetNotebookId, const QString& targetParentId, bool toLoose) {
    if (!targetParentId.isEmpty()) {
        return !store_.transferTreeNode(QStringLiteral("page"), pageId, QStringLiteral("page"), targetParentId, false).isEmpty();
    }
    if (!targetNotebookId.isEmpty()) {
        return !store_.transferTreeNode(QStringLiteral("page"), pageId, QStringLiteral("notebook"), targetNotebookId, false).isEmpty();
    }
    if (!toLoose) return false;

    if (store_.isFilePageId(pageId) || store_.isBuiltInPage(pageId)) return false;
    const auto source = store_.getPage(pageId);
    if (source.isEmpty() || source.value(QStringLiteral("isIncomingSharedPage")).toBool()) return false;

    const auto allPages = store_.getAllPages();
    QHash<QString, QVariantMap> byId;
    QHash<QString, QStringList> children;
    for (const auto& entry : allPages) {
        const auto m = entry.toMap();
        const auto id = m.value(QStringLiteral("pageId")).toString();
        byId.insert(id, m);
        children[m.value(QStringLiteral("parentId")).toString()].append(id);
    }
    if (!byId.contains(pageId)) return false;

    QStringList orderedIds{pageId};
    QSet<QString> included;
    for (int i = 0; i < orderedIds.size(); ++i) {
        const auto id = orderedIds.at(i);
        if (included.contains(id)) return false;
        included.insert(id);
        if (byId.value(id).value(QStringLiteral("isIncomingSharedPage")).toBool()) return false;
        orderedIds.append(children.value(id));
    }

    QHash<QString, int> placedDepth;
    QVariantList placements;
    placements.reserve(orderedIds.size());
    for (const auto& id : orderedIds) {
        const auto m = byId.value(id);
        const bool isRoot = (id == pageId);
        const QString newParent = isRoot ? QStringLiteral("") : m.value(QStringLiteral("parentId")).toString();
        const int newDepth = isRoot ? 0 : placedDepth.value(newParent) + 1;
        const int order = isRoot ? 0 : m.value(QStringLiteral("sortOrder")).toInt();
        placedDepth.insert(id, newDepth);
        placements.append(QVariantMap{
            {QStringLiteral("pageId"), id},
            {QStringLiteral("notebookId"), QStringLiteral("")},
            {QStringLiteral("parentId"), newParent},
            {QStringLiteral("depth"), newDepth},
            {QStringLiteral("sortOrder"), order},
        });
    }
    store_.updatePageTreePlacements(placements);
    return true;
}

void DataStoreWorkspace::deletePage(const QString& pageId) {
    store_.deletePage(pageId);
}

bool DataStoreWorkspace::restoreTrashedPage(const QString& pageId) {
    return store_.restoreTrashedPage(pageId);
}

QString DataStoreWorkspace::journalPathPattern() {
    return store_.journalPathPattern();
}

QString DataStoreWorkspace::dailyPageId(const QString& date) {
    return store_.dailyPageId(date);
}

QString DataStoreWorkspace::ensureDailyPage(const QString& date) {
    return store_.ensureDailyPage(date);
}

QString DataStoreWorkspace::createPageFromTemplate(const QString& templatePageId, const QString& title,
                                                   const QString& parentId, const QString& notebookId,
                                                   int depth, bool expandMacros) {
    return store_.createPageFromTemplate(templatePageId, title, parentId, notebookId, depth, 0, expandMacros);
}

QList<PageHistoryEntry> DataStoreWorkspace::pageHistory(const QString& pageId) {
    QList<PageHistoryEntry> out;
    const auto rows = store_.getPageHistory(pageId);
    out.reserve(rows.size());
    for (const auto& item : rows) {
        const auto m = item.toMap();
        PageHistoryEntry entry;
        entry.id = m.value(QStringLiteral("id")).toLongLong();
        entry.groupId = m.value(QStringLiteral("groupId")).toString();
        entry.recordedAt = m.value(QStringLiteral("recordedAt")).toLongLong();
        entry.startedAt = m.value(QStringLiteral("startedAt")).toLongLong();
        entry.changeCount = m.value(QStringLiteral("changeCount")).toInt();
        entry.title = m.value(QStringLiteral("title")).toString();
        entry.markdown = m.value(QStringLiteral("content")).toString();
        entry.previousTitle = m.value(QStringLiteral("previousTitle")).toString();
        entry.previousMarkdown = m.value(QStringLiteral("previousContent")).toString();
        out.append(std::move(entry));
    }
    return out;
}

ApiResult<std::unique_ptr<DocumentAdapter>> HeadlessDocumentAdapterFactory::adapterFor(const QString& pageId, DocumentIntent) {
    if (store_.getPage(pageId).isEmpty()) {
        return fail<std::unique_ptr<DocumentAdapter>>(ErrorCode::NotFound, QStringLiteral("Page not found: ") + pageId, // i18n-ignore: API protocol text stays English
                                                      QJsonObject{{QStringLiteral("kind"), QStringLiteral("page")}, {QStringLiteral("id"), pageId}});
    }
    return ApiResult<std::unique_ptr<DocumentAdapter>>::ok(std::make_unique<HeadlessDocumentAdapter>(store_, pageId));
}

DataStoreServices::DataStoreServices(DataStore& store, LiveDocumentRegistry* registry)
    : store_(store), registry_(registry), workspace_(store), documents_(store) {
    if (registry_) live_ = std::make_unique<LiveDocumentAdapterFactory>(*registry_, documents_);
}

DataStoreServices::~DataStoreServices() = default;

ExecutionContext DataStoreServices::context(bool unbounded) const {
    ExecutionContext ctx;
    ctx.services.workspace = &workspace_;
    ctx.services.documents = live_ ? static_cast<DocumentAdapterFactory*>(live_.get()) : &documents_;
    ctx.capabilities = capability::trustedLocalUser();
    if (live_ && registry_) {
        ctx.services.mode = QStringLiteral("live");
        ctx.services.hasUi = true;
        ctx.capabilities.insert(capability::kUiNavigate);
        LiveDocumentRegistry* reg = registry_;
        ctx.services.openPage = [reg](const QString& pageId, bool newTab) {
            return reg->openPage(pageId, newTab);
        };
    }
    ctx.services.markdownToHtml = [](const QString& markdown) {
        const Cmark cmark;
        return cmark.toHtml(markdown);
    };
    ctx.services.applicationVersion = QStringLiteral(ZINC_APP_VERSION);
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
