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

ApiResult<EditOutcome> LiveDocumentAdapter::apply(const EditPlan& plan, const Precondition& precondition, const ApplyOptions& options) {
    if (plan.kind != EditPlan::Kind::InsertBlocksAfterOrigin) {
        return fail<EditOutcome>(ErrorCode::UnsupportedOperation, QStringLiteral("This edit is not available for an open page yet")); // i18n-ignore: API protocol text stays English
    }
    if (const auto invalid = validateInsertBlocks(plan.blocks)) return ApiResult<EditOutcome>::err(*invalid);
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

    const auto handle = decodeBlockHandle(precondition.origin.value(QStringLiteral("blockHandle")).toString());
    if (!handle) {
        return fail<EditOutcome>(ErrorCode::InvalidArguments, QStringLiteral("The block handle is not valid"), // i18n-ignore: API protocol text stays English
                                 QJsonObject{{QStringLiteral("reason"), QStringLiteral("malformed-handle")}});
    }
    // The handle belongs to another live copy of this page that is not the one allowed to take the edit
    // (another copy holds unsaved changes): refuse rather than guess (ownership doc 3.2).
    if (handle->kind != BlockHandle::Kind::Headless && handle->registrationId != registrationId_) {
        if (const auto* other = registry_.find(handle->registrationId); other && other->info().pageId == pageId_) {
            return fail<EditOutcome>(ErrorCode::DocumentBusy, QStringLiteral("Another copy of this page holds unsaved changes"), // i18n-ignore: API protocol text stays English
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
    if (const auto reason = staleReason(*handle, target)) return ApiResult<EditOutcome>::err(staleTarget(*reason));

    const auto currentRevision = revisionFor(pageId_, endpoint_->currentMarkdown());
    if (precondition.expectedRevision && *precondition.expectedRevision != currentRevision) {
        return ApiResult<EditOutcome>::err(staleTarget(QStringLiteral("revision-changed"),
                                                       QJsonObject{{QStringLiteral("expectedRevision"), *precondition.expectedRevision},
                                                                   {QStringLiteral("currentRevision"), currentRevision}}));
    }

    auto inserted = endpoint_->insertAfter(*handle, plan.blocks);
    if (inserted.is_err()) return ApiResult<EditOutcome>::err(inserted.unwrap_err());

    EditOutcome outcome;
    outcome.inserted = inserted.unwrap();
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

    // A clean editor holds exactly what storage holds, so a read is answered from storage; a dirty one
    // is the only copy with newer text and answers itself.
    if (intent == DocumentIntent::Read && chosen->info().state == EndpointState::Clean) {
        return headless_.adapterFor(pageId, intent);
    }
    if (intent == DocumentIntent::Write && chosen->info().state == EndpointState::Clean) {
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
