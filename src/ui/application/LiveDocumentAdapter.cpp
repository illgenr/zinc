#include "ui/application/LiveDocumentAdapter.hpp"

#include <QJsonArray>

#include "application/DocumentTransform.hpp"
#include "application/Revision.hpp"

namespace zinc::ui {

using namespace application;

namespace {

ApiError staleTarget(const QString& reason, QJsonObject extra = {}) {
    extra.insert(QStringLiteral("reason"), reason);
    return makeError(ErrorCode::StaleTarget, QStringLiteral("The target is no longer valid: ") + reason, std::move(extra)); // i18n-ignore: API protocol text stays English
}

} // namespace

LiveDocumentAdapter::LiveDocumentAdapter(LiveDocumentRegistry& registry, LiveDocumentEndpoint* endpoint, QString pageId)
    : registry_(registry), endpoint_(endpoint), pageId_(std::move(pageId)) {
    if (endpoint_) registrationId_ = endpoint_->info().registrationId;
}

ApiResult<DocumentSnapshot> LiveDocumentAdapter::read() {
    if (!endpoint_) return ApiResult<DocumentSnapshot>::err(staleTarget(QStringLiteral("page-closed")));
    const auto markdown = endpoint_->currentMarkdown();
    return ApiResult<DocumentSnapshot>::ok(DocumentSnapshot{markdown, revisionFor(pageId_, markdown),
                                                            endpoint_->info().state == EndpointState::Dirty, QStringLiteral("live")});
}

ApiResult<DocumentBlocks> LiveDocumentAdapter::listBlocks() {
    if (!endpoint_ || registry_.find(registrationId_) != endpoint_.data()) {
        return ApiResult<DocumentBlocks>::err(staleTarget(QStringLiteral("page-closed")));
    }
    const auto info = endpoint_->info();
    if (info.state == EndpointState::Loading) {
        return fail<DocumentBlocks>(ErrorCode::DocumentBusy, QStringLiteral("The page is still loading"), // i18n-ignore: API protocol text stays English
                                    QJsonObject{{QStringLiteral("reason"), QStringLiteral("loading")}});
    }
    auto blocks = endpoint_->listBlocks();
    if (blocks.is_err()) return ApiResult<DocumentBlocks>::err(blocks.unwrap_err());
    const auto revision = revisionFor(pageId_, endpoint_->currentMarkdown());
    return ApiResult<DocumentBlocks>::ok(DocumentBlocks{revision, std::move(blocks.unwrap())});
}

ApiResult<EditOutcome> LiveDocumentAdapter::apply(const EditPlan& plan, const Precondition& precondition, const ApplyOptions& options) {
    if (plan.kind == EditPlan::Kind::InsertBlocksAfterOrigin) {
        if (const auto invalid = validateInsertBlocks(plan.blocks)) return ApiResult<EditOutcome>::err(*invalid);
    } else if (plan.kind == EditPlan::Kind::UpdateBlock) {
        if (const auto invalid = validateBlock(plan.block)) return ApiResult<EditOutcome>::err(*invalid);
    } else if (plan.kind == EditPlan::Kind::BatchEdit) {
        if (const auto invalid = validateBatchSteps(plan.steps)) return ApiResult<EditOutcome>::err(*invalid);
    }

    if (!endpoint_ || registry_.find(registrationId_) != endpoint_.data()) {
        return ApiResult<EditOutcome>::err(staleTarget(QStringLiteral("page-closed")));
    }
    const auto info = endpoint_->info();
    if (info.readOnly) {
        return fail<EditOutcome>(ErrorCode::ReadOnly, QStringLiteral("The page is read-only"), // i18n-ignore: API protocol text stays English
                                 QJsonObject{{QStringLiteral("pageId"), pageId_}, {QStringLiteral("reason"), QStringLiteral("read-only")}});
    }
    if (info.state == EndpointState::Loading) {
        return fail<EditOutcome>(ErrorCode::DocumentBusy, QStringLiteral("The page is still loading"), // i18n-ignore: API protocol text stays English
                                 QJsonObject{{QStringLiteral("reason"), QStringLiteral("loading")}});
    }

    const auto checkHandle = [&](const QString& raw, const QString& path) -> ApiResult<BlockHandle> {
        const auto decoded = decodeBlockHandle(raw);
        if (!decoded) {
            return fail<BlockHandle>(ErrorCode::InvalidArguments, QStringLiteral("The block handle is not valid"), // i18n-ignore: API protocol text stays English
                                     QJsonObject{{QStringLiteral("path"), path}, {QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
        }
        // The handle belongs to another live copy of this page that is not the one allowed to take the edit
        // (another copy holds unsaved changes): refuse rather than guess (ownership doc 3.2).
        if (decoded->kind != BlockHandle::Kind::Headless && decoded->registrationId != registrationId_) {
            if (const auto* other = registry_.find(decoded->registrationId); other && other->info().pageId == pageId_) {
                return fail<BlockHandle>(ErrorCode::DocumentBusy, QStringLiteral("Another copy of this page holds unsaved changes"), // i18n-ignore: API protocol text stays English
                                         QJsonObject{{QStringLiteral("reason"), QStringLiteral("other-copy-owns-page")}});
            }
        }
        HandleTarget target;
        target.registrationId = registrationId_;
        target.kind = info.kind;
        target.epoch = endpoint_->epoch();
        target.textSeq = endpoint_->textSeq();
        const QPointer<LiveDocumentEndpoint> endpoint = endpoint_;
        target.hasBlock = [endpoint](const QString& blockId) { return endpoint && endpoint->hasBlock(blockId); };
        if (const auto reason = staleReason(*decoded, target)) return ApiResult<BlockHandle>::err(staleTarget(*reason));
        return ApiResult<BlockHandle>::ok(*decoded);
    };

    std::optional<BlockHandle> primaryHandle;
    std::optional<BlockHandle> moveTargetHandle;
    if (plan.kind == EditPlan::Kind::BatchEdit) {
        for (int i = 0; i < plan.steps.size(); ++i) {
            const auto& step = plan.steps.at(i);
            const auto h = checkHandle(step.handle, QStringLiteral("params.operations[%1].handle").arg(i));
            if (h.is_err()) return ApiResult<EditOutcome>::err(h.unwrap_err());
            if (step.kind == DocumentEditStep::Kind::Move) {
                const auto th = checkHandle(step.targetHandle, QStringLiteral("params.operations[%1].targetHandle").arg(i));
                if (th.is_err()) return ApiResult<EditOutcome>::err(th.unwrap_err());
            }
        }
    } else if (plan.kind == EditPlan::Kind::ReplaceSelection) {
        const QString rawHandle = precondition.origin.value(QStringLiteral("blockHandle")).toString();
        if (!rawHandle.isEmpty()) {
            auto h = checkHandle(rawHandle, QStringLiteral("origin.blockHandle"));
            if (h.is_err()) return ApiResult<EditOutcome>::err(h.unwrap_err());
            primaryHandle = h.unwrap();
        }
    } else if (plan.kind != EditPlan::Kind::ReplaceMarkdown) {
        auto h = checkHandle(precondition.origin.value(QStringLiteral("blockHandle")).toString(), QStringLiteral("params.handle"));
        if (h.is_err()) return ApiResult<EditOutcome>::err(h.unwrap_err());
        primaryHandle = h.unwrap();
    }
    if (plan.kind == EditPlan::Kind::MoveBlock) {
        auto th = checkHandle(plan.targetHandle, QStringLiteral("params.targetHandle"));
        if (th.is_err()) return ApiResult<EditOutcome>::err(th.unwrap_err());
        moveTargetHandle = th.unwrap();
    }

    const auto currentRevision = revisionFor(pageId_, endpoint_->currentMarkdown());
    if (precondition.expectedRevision && *precondition.expectedRevision != currentRevision) {
        return ApiResult<EditOutcome>::err(staleTarget(QStringLiteral("revision-changed"),
                                                       QJsonObject{{QStringLiteral("expectedRevision"), *precondition.expectedRevision},
                                                                   {QStringLiteral("currentRevision"), currentRevision}}));
    }

    EditOutcome outcome;
    switch (plan.kind) {
    case EditPlan::Kind::ReplaceMarkdown: {
        auto replaced = endpoint_->replaceMarkdown(plan.markdown);
        if (replaced.is_err()) return ApiResult<EditOutcome>::err(replaced.unwrap_err());
        break;
    }
    case EditPlan::Kind::InsertBlocksAfterOrigin: {
        auto inserted = endpoint_->insertAfter(*primaryHandle, plan.blocks);
        if (inserted.is_err()) return ApiResult<EditOutcome>::err(inserted.unwrap_err());
        outcome.inserted = inserted.unwrap();
        break;
    }
    case EditPlan::Kind::UpdateBlock: {
        auto updated = endpoint_->updateBlock(*primaryHandle, plan.block);
        if (updated.is_err()) return ApiResult<EditOutcome>::err(updated.unwrap_err());
        outcome.handle = updated.unwrap();
        outcome.type = plan.block.type;
        break;
    }
    case EditPlan::Kind::DeleteBlock: {
        auto deleted = endpoint_->deleteBlock(*primaryHandle);
        if (deleted.is_err()) return ApiResult<EditOutcome>::err(deleted.unwrap_err());
        break;
    }
    case EditPlan::Kind::MoveBlock: {
        auto moved = endpoint_->moveBlock(*primaryHandle, *moveTargetHandle, plan.position == QLatin1String("before"));
        if (moved.is_err()) return ApiResult<EditOutcome>::err(moved.unwrap_err());
        outcome.handle = moved.unwrap();
        break;
    }
    case EditPlan::Kind::BatchEdit: {
        auto batch = endpoint_->applyBatch(plan.steps);
        if (batch.is_err()) return ApiResult<EditOutcome>::err(batch.unwrap_err());
        outcome.inserted = batch.unwrap();
        outcome.appliedCount = static_cast<int>(plan.steps.size());
        break;
    }
    case EditPlan::Kind::ReplaceSelection: {
        auto replaced = endpoint_->replaceSelection(plan.anchorId, plan.selectionStart, plan.selectionEnd,
                                                    plan.expectedText, plan.replacementText);
        if (replaced.is_err()) return ApiResult<EditOutcome>::err(replaced.unwrap_err());
        break;
    }
    }

    outcome.revision = revisionFor(pageId_, endpoint_->currentMarkdown());
    outcome.durability = QStringLiteral("accepted");
    if (options.flush) {
        if (!endpoint_->flush()) {
            return fail<EditOutcome>(ErrorCode::SaveFailed, QStringLiteral("The edit was applied but saving the page failed"), // i18n-ignore: API protocol text stays English
                                     QJsonObject{{QStringLiteral("applied"), true},
                                                 {QStringLiteral("revision"), outcome.revision},
                                                 {QStringLiteral("durability"), QStringLiteral("accepted")},
                                                 {QStringLiteral("stage"), QStringLiteral("flush")}});
        }
        outcome.durability = QStringLiteral("persisted");
    }
    return ApiResult<EditOutcome>::ok(std::move(outcome));
}

LiveDocumentAdapterFactory::LiveDocumentAdapterFactory(LiveDocumentRegistry& registry, DocumentAdapterFactory& headless)
    : registry_(registry), headless_(headless) {}

ApiResult<std::unique_ptr<DocumentAdapter>> LiveDocumentAdapterFactory::adapterFor(const QString& pageId, DocumentIntent intent) {
    return adapterFor(pageId, intent, QString());
}

ApiResult<std::unique_ptr<DocumentAdapter>> LiveDocumentAdapterFactory::adapterFor(const QString& pageId, DocumentIntent intent,
                                                                                    const QString& preferredRegistration) {
    using Result = ApiResult<std::unique_ptr<DocumentAdapter>>;
    const auto endpoints = registry_.endpointsFor(pageId);
    QList<EndpointInfo> infos;
    for (const auto* e : endpoints) infos.append(e->info());
    const auto authority = chooseAuthority(infos, preferredRegistration);

    switch (authority.kind) {
    case Authority::Kind::Headless:
        return headless_.adapterFor(pageId, intent);
    case Authority::Kind::Busy: {
        QJsonObject details{{QStringLiteral("reason"), authority.busyReason}, {QStringLiteral("pageId"), pageId}};
        if (authority.copies > 0) details.insert(QStringLiteral("copies"), authority.copies);
        return fail<std::unique_ptr<DocumentAdapter>>(ErrorCode::DocumentBusy, // i18n-ignore: API protocol text stays English
                                                      authority.busyReason == QLatin1String("loading")
                                                          ? QStringLiteral("The page is still loading") // i18n-ignore: API protocol text stays English
                                                          : QStringLiteral("The page has unsaved changes in more than one place"), // i18n-ignore: API protocol text stays English
                                                      details);
    }
    case Authority::Kind::Endpoint:
        break;
    }

    LiveDocumentEndpoint* chosen = registry_.find(authority.registrationId);
    if (!chosen) return headless_.adapterFor(pageId, intent);

    if (chosen->info().state == EndpointState::Clean) {
        // Behind storage (a hidden editor that has not merged a remote change yet): catch up first.
        auto saved = headless_.adapterFor(pageId, DocumentIntent::Read);
        if (saved.is_ok()) {
            const auto snapshot = saved.unwrap()->read();
            if (snapshot.is_ok() && snapshot.unwrap().markdown != chosen->baselineMarkdown()) {
                chosen->syncFromStorage();
                chosen = registry_.find(authority.registrationId);
                if (!chosen) return headless_.adapterFor(pageId, intent);
            }
        }
    }
    return Result::ok(std::make_unique<LiveDocumentAdapter>(registry_, chosen, pageId));
}

} // namespace zinc::ui
