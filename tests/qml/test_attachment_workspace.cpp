#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <QImage>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThreadPool>

#include "ui/AttachmentAsyncImageProvider.hpp"

TEST_CASE("Attachment requests queued before a workspace change cannot load the new workspace", "[workspace][attachments]") {
    QTemporaryDir a, b;
    QImage red(2, 2, QImage::Format_ARGB32), blue(2, 2, QImage::Format_ARGB32);
    red.fill(Qt::red);
    blue.fill(Qt::blue);
    REQUIRE(red.save(a.filePath("same-id"), "PNG"));
    REQUIRE(blue.save(b.filePath("same-id"), "PNG"));
    zinc::ui::AttachmentAsyncImageProvider provider(a.path());
    auto* pool = QThreadPool::globalInstance();
    const auto oldLimit = pool->maxThreadCount();
    pool->waitForDone();
    pool->setMaxThreadCount(1);
    QSemaphore started, release;
    pool->start([&] { started.release(); release.acquire(); });
    started.acquire();
    struct ReleaseWorker {
        QSemaphore& release;
        QThreadPool* pool;
        int limit;
        ~ReleaseWorker() { release.release(); pool->waitForDone(); pool->setMaxThreadCount(limit); }
    } releaseWorker{release, pool, oldLimit};
    std::unique_ptr<QQuickImageResponse> old(provider.requestImageResponse("same-id", {}));
    QSignalSpy oldFinished(old.get(), &QQuickImageResponse::finished);
    provider.setAttachmentsPath(b.path());
    release.release();
    REQUIRE(oldFinished.wait(5000));
    REQUIRE(old->textureFactory() == nullptr);

    std::unique_ptr<QQuickImageResponse> current(provider.requestImageResponse("same-id", {}));
    QSignalSpy currentFinished(current.get(), &QQuickImageResponse::finished);
    REQUIRE(currentFinished.wait(5000));
    std::unique_ptr<QQuickTextureFactory> texture(current->textureFactory());
    REQUIRE(texture);
    REQUIRE(texture->image().pixelColor(0, 0) == QColor(Qt::blue));
    provider.setAttachmentsPath({});
    std::unique_ptr<QQuickImageResponse> closed(provider.requestImageResponse("same-id", {}));
    QSignalSpy closedFinished(closed.get(), &QQuickImageResponse::finished);
    REQUIRE(closedFinished.wait(5000));
    REQUIRE(closed->textureFactory() == nullptr);
}

TEST_CASE("Attachment provider rejects a URL belonging to a previous session", "[workspace][attachments]") {
    QTemporaryDir temporary;
    QImage image(2, 2, QImage::Format_ARGB32);
    image.fill(Qt::red);
    REQUIRE(image.save(temporary.filePath("same-id"), "PNG"));
    zinc::ui::AttachmentAsyncImageProvider provider(temporary.path(), "current-session");
    std::unique_ptr<QQuickImageResponse> response(provider.requestImageResponse("same-id?session=old-session", {}));
    QSignalSpy finished(response.get(), &QQuickImageResponse::finished);
    REQUIRE(finished.wait(5000));
    std::unique_ptr<QQuickTextureFactory> texture(response->textureFactory());
    REQUIRE_FALSE(texture);
    std::unique_ptr<QQuickImageResponse> current(provider.requestImageResponse("same-id?session=current-session", {}));
    QSignalSpy currentFinished(current.get(), &QQuickImageResponse::finished);
    REQUIRE(currentFinished.wait(5000));
    std::unique_ptr<QQuickTextureFactory> currentTexture(current->textureFactory());
    REQUIRE(currentTexture);
    REQUIRE(currentTexture->image().pixelColor(0, 0) == QColor(Qt::red));
}
