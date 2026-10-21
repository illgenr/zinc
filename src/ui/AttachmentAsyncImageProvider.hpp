#pragma once

#include <QQuickAsyncImageProvider>
#include <memory>

namespace zinc::ui {

struct AttachmentImageContext;

class AttachmentAsyncImageProvider : public QQuickAsyncImageProvider {
public:
    explicit AttachmentAsyncImageProvider(const QString& path, const QString& sessionId = {});
    void setAttachmentsPath(const QString& path, const QString& sessionId = {});

    QQuickImageResponse *requestImageResponse(const QString &id,
                                              const QSize &requestedSize) override;

private:
    std::shared_ptr<AttachmentImageContext> m_context;
};

} // namespace zinc::ui
