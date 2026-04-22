#include "ui/PageSyncDelta.hpp"

#include "ui/TextDiff.hpp"

namespace zinc::ui {

PageSyncDelta build_page_sync_delta(const QString& baseUpdatedAt,
                                    const QString& baseMarkdown,
                                    const QString& updatedAt,
                                    const QString& latestMarkdown) {
    PageSyncDelta delta;
    delta.base_updated_at = baseUpdatedAt;
    delta.base_content_markdown = baseMarkdown;
    delta.updated_at = updatedAt;

    TextDiff diff;
    const auto patch = diff.computeContentPatch(baseMarkdown, latestMarkdown);
    if (!patch.isEmpty() && patch.toUtf8().size() < latestMarkdown.toUtf8().size()) {
        delta.content_patch = patch;
        return delta;
    }

    delta.content_markdown = latestMarkdown;
    delta.force_full = true;
    return delta;
}

bool page_sync_delta_uses_patch(const PageSyncDelta& delta) {
    return !delta.content_patch.isEmpty() && !delta.force_full;
}

} // namespace zinc::ui
