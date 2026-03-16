#include "ui/AttachmentAsyncImageProvider.hpp"

#include <QImage>
#include <QImageReader>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QStandardPaths>
#include <QThreadPool>
#include <QDebug>


namespace zinc::ui {

Q_LOGGING_CATEGORY(zincAttachmentsLog, "zinc.attachments")

namespace {

QString resolve_attachments_dir() {
    const auto overrideDir = qEnvironmentVariable("ZINC_ATTACHMENTS_DIR");
    if (!overrideDir.isEmpty()) {
        QDir dir(overrideDir);
        if (!dir.exists()) {
            dir.mkpath(".");
        }
        return dir.absolutePath();
    }

    const auto overrideDb = qEnvironmentVariable("ZINC_DB_PATH");
    if (!overrideDb.isEmpty()) {
        QFileInfo info(overrideDb);
        QDir dir(info.absolutePath() + "/attachments");
        if (!dir.exists()) {
            dir.mkpath(".");
        }
        return dir.absolutePath();
    }

    QString dataPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir dir(dataPath + "/attachments");
    if (!dir.exists()) {
        dir.mkpath(".");
    }
    return dir.absolutePath();
}

QString normalize_attachment_id(QString id) {
    if (id.startsWith('/')) id.remove(0, 1);
    const auto queryIndex = id.indexOf('?');
    if (queryIndex >= 0) id = id.left(queryIndex);
    return id;
}

bool is_safe_attachment_id(const QString &id) {
    if (id.isEmpty()) return false;
    if (id.contains('/') || id.contains('\\')) return false;
    return true;
}

QImage decode_attachment_image(const QString &id, const QSize &requestedSize) {
    QImage out;

    const auto normalizedId = normalize_attachment_id(id);
    if (!is_safe_attachment_id(normalizedId)) {
        return out;
    }

    const auto path = resolve_attachments_dir() + "/" + normalizedId;
    QFile f(path);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        return out;
    }

    QImageReader reader(&f);
    reader.setAutoTransform(true);

    if (requestedSize.isValid()) {
        const auto originalSize = reader.size();
        if (originalSize.isValid() && originalSize.width() > 0 && originalSize.height() > 0) {
            auto target = originalSize;
            target.scale(requestedSize, Qt::KeepAspectRatio);
            if (target.isValid()) {
                reader.setScaledSize(target);
            }
        } else {
            reader.setScaledSize(requestedSize);
        }
    }

    out = reader.read();
    return out;
}

} // namespace

class AttachmentImageResponseRunnable;

class AttachmentImageResponse : public QQuickImageResponse {
public:
    AttachmentImageResponse(const QString &id, const QSize &requestedSize);

    QQuickTextureFactory *textureFactory() const override { return m_textureFactory; }

private:
    void handleDone(QImage image);

    QQuickTextureFactory *m_textureFactory = nullptr;
};

class AttachmentImageResponseRunnable : public QObject, public QRunnable {
    Q_OBJECT
signals:
    void done(QImage image);

public:
    AttachmentImageResponseRunnable(QString id, QSize requestedSize)
        : m_id(std::move(id)), m_requestedSize(requestedSize) {
        setAutoDelete(true);
    }

    void run() override {
        QImage image = decode_attachment_image(m_id, m_requestedSize);
        emit done(image);
    }

private:
    QString m_id;
    QSize m_requestedSize;
};

AttachmentImageResponse::AttachmentImageResponse(const QString &id,
                                                 const QSize &requestedSize) {
    if (id.isEmpty()) {
        QMetaObject::invokeMethod(this, "finished", Qt::QueuedConnection);
        return;
    }
    auto *runnable = new AttachmentImageResponseRunnable(id, requestedSize);
    connect(runnable, &AttachmentImageResponseRunnable::done, this,
            &AttachmentImageResponse::handleDone, Qt::QueuedConnection);
    QThreadPool::globalInstance()->start(runnable);
}

void AttachmentImageResponse::handleDone(QImage image) {
    if (!image.isNull()) {
        m_textureFactory = QQuickTextureFactory::textureFactoryForImage(image);
    }
    emit finished();
}

AttachmentAsyncImageProvider::AttachmentAsyncImageProvider() = default;

QQuickImageResponse *AttachmentAsyncImageProvider::requestImageResponse(
    const QString &id, const QSize &requestedSize) {
    if (qEnvironmentVariableIsSet("ZINC_DEBUG_ATTACHMENTS")) {
        qInfo() << "AttachmentAsyncImageProvider: requestImageResponse id=" << id
                << "requestedSize=" << requestedSize;
    } else {
        qCDebug(zincAttachmentsLog) << "requestImageResponse id=" << id
                                   << "requestedSize=" << requestedSize;
    }

    const auto normalizedId = normalize_attachment_id(id);
    if (!is_safe_attachment_id(normalizedId)) {
        qWarning() << "AttachmentAsyncImageProvider: Unsafe attachment id=" << id;
        return new AttachmentImageResponse(QString(), QSize());
    }

    return new AttachmentImageResponse(normalizedId, requestedSize);
}

} // namespace zinc::ui

#include "AttachmentAsyncImageProvider.moc"
