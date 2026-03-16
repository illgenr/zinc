#pragma once

#include <QQuickAsyncImageProvider>

namespace zinc::ui {

class AttachmentAsyncImageProvider : public QQuickAsyncImageProvider {
public:
    AttachmentAsyncImageProvider();

    QQuickImageResponse *requestImageResponse(const QString &id,
                                              const QSize &requestedSize) override;
};

} // namespace zinc::ui
