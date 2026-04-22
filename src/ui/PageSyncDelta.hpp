#pragma once

#include <QString>

namespace zinc::ui {

struct PageSyncDelta {
    QString base_updated_at;
    QString base_content_markdown;
    QString updated_at;
    QString content_patch;
    QString content_markdown;
    bool force_full = false;
};

[[nodiscard]] PageSyncDelta build_page_sync_delta(const QString& baseUpdatedAt,
                                                  const QString& baseMarkdown,
                                                  const QString& updatedAt,
                                                  const QString& latestMarkdown);

[[nodiscard]] bool page_sync_delta_uses_patch(const PageSyncDelta& delta);

} // namespace zinc::ui
