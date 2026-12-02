#pragma once

// The document seam over live editors (docs/application-api-ownership.md sections 3, 6 and 8): the
// factory chooses the authority for a page with the pure chooseAuthority() and returns a live adapter
// bound to that editor, or delegates to the headless factory when no editor holds the page.

#include <QPointer>

#include <memory>

#include "application/DocumentAdapter.hpp"
#include "application/WorkspaceStore.hpp"
#include "ui/application/LiveDocumentRegistry.hpp"

namespace zinc::ui {

class LiveDocumentAdapter final : public application::DocumentAdapter {
public:
    LiveDocumentAdapter(LiveDocumentRegistry& registry, LiveDocumentEndpoint* endpoint, QString pageId);

    [[nodiscard]] QString pageId() const override { return pageId_; }
    [[nodiscard]] application::ApiResult<application::DocumentSnapshot> read() override;
    [[nodiscard]] application::ApiResult<application::DocumentBlocks> listBlocks() override;
    [[nodiscard]] application::ApiResult<application::EditOutcome> apply(const application::EditPlan& plan,
                                                                         const application::Precondition& precondition,
                                                                         const application::ApplyOptions& options) override;

private:
    LiveDocumentRegistry& registry_;
    QPointer<LiveDocumentEndpoint> endpoint_;
    QString pageId_;
    QString registrationId_;
};

class LiveDocumentAdapterFactory final : public application::DocumentAdapterFactory {
public:
    LiveDocumentAdapterFactory(LiveDocumentRegistry& registry, application::DocumentAdapterFactory& headless);

    [[nodiscard]] application::ApiResult<std::unique_ptr<application::DocumentAdapter>> adapterFor(
        const QString& pageId, application::DocumentIntent intent) override;
    [[nodiscard]] application::ApiResult<std::unique_ptr<application::DocumentAdapter>> adapterFor(
        const QString& pageId, application::DocumentIntent intent, const QString& preferredRegistration) override;

private:
    LiveDocumentRegistry& registry_;
    application::DocumentAdapterFactory& headless_;
};

} // namespace zinc::ui
