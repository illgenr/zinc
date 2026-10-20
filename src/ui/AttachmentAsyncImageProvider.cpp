#include "ui/AttachmentAsyncImageProvider.hpp"

#include <QImage>
#include <QImageReader>
#include <QDir>
#include <QFile>
#include <QUrlQuery>
#include <QLoggingCategory>
#include <QMutex>
#include <QMutexLocker>
#include <QThreadPool>
#include <QDebug>


namespace zinc::ui {

struct AttachmentImageContext {
    QMutex mutex;
    QString path;
    QString sessionId;
    quint64 generation = 0;
};


Q_LOGGING_CATEGORY(zincAttachmentsLog, "zinc.attachments")

namespace {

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

QImage decode_attachment_image(const QString &path, const QSize &requestedSize) {
    QImage out;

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
    AttachmentImageResponse(QString path, const QSize &requestedSize,
                            std::shared_ptr<AttachmentImageContext> context, quint64 generation);

    QQuickTextureFactory *textureFactory() const override { return m_textureFactory; }
    QString errorString() const override {
        return m_textureFactory ? QString() : QStringLiteral("Attachment image is unavailable"); // i18n-ignore: logged by the QML engine
    }

private:
    void handleDone(QImage image);

    QQuickTextureFactory *m_textureFactory = nullptr;
    std::shared_ptr<AttachmentImageContext> m_context;
    quint64 m_generation;
};

class AttachmentImageResponseRunnable : public QObject, public QRunnable {
    Q_OBJECT
signals:
    void done(QImage image);

public:
    AttachmentImageResponseRunnable(QString path, QSize requestedSize)
        : m_path(std::move(path)), m_requestedSize(requestedSize) {
        setAutoDelete(true);
    }

    void run() override {
        QImage image = decode_attachment_image(m_path, m_requestedSize);
        emit done(image);
    }

private:
    QString m_path;
    QSize m_requestedSize;
};

AttachmentImageResponse::AttachmentImageResponse(QString path, const QSize &requestedSize,
                                                 std::shared_ptr<AttachmentImageContext> context, quint64 generation)
    : m_context(std::move(context)), m_generation(generation) {
    if (path.isEmpty()) {
        QMetaObject::invokeMethod(this, "finished", Qt::QueuedConnection);
        return;
    }
    auto *runnable = new AttachmentImageResponseRunnable(std::move(path), requestedSize);
    connect(runnable, &AttachmentImageResponseRunnable::done, this,
            &AttachmentImageResponse::handleDone, Qt::QueuedConnection);
    QThreadPool::globalInstance()->start(runnable);
}

void AttachmentImageResponse::handleDone(QImage image) {
    QMutexLocker locker(&m_context->mutex);
    if (m_generation == m_context->generation && !image.isNull()) {
        m_textureFactory = QQuickTextureFactory::textureFactoryForImage(image);
    }
    locker.unlock();
    emit finished();
}

AttachmentAsyncImageProvider::AttachmentAsyncImageProvider(const QString& path, const QString& sessionId)
    : m_context(std::make_shared<AttachmentImageContext>()) {
    setAttachmentsPath(path, sessionId);
}

void AttachmentAsyncImageProvider::setAttachmentsPath(const QString& path, const QString& sessionId) {
    QMutexLocker locker(&m_context->mutex);
    if (m_context->path == path && m_context->sessionId == sessionId) return;
    m_context->path = path;
    m_context->sessionId = sessionId;
    ++m_context->generation;
}

QQuickImageResponse *AttachmentAsyncImageProvider::requestImageResponse(
    const QString &id, const QSize &requestedSize) {
    if (qEnvironmentVariableIsSet("ZINC_DEBUG_ATTACHMENTS")) {
        qInfo() << "AttachmentAsyncImageProvider: requestImageResponse id=" << id
                << "requestedSize=" << requestedSize;
    } else {
        qCDebug(zincAttachmentsLog) << "requestImageResponse id=" << id
                                   << "requestedSize=" << requestedSize;
    }

    QMutexLocker locker(&m_context->mutex);
    const auto queryIndex = id.indexOf('?');
    const QUrlQuery query(queryIndex >= 0 ? id.mid(queryIndex + 1) : QString());
    if (query.hasQueryItem("session") && query.queryItemValue("session") != m_context->sessionId) {
        return new AttachmentImageResponse({}, {}, m_context, m_context->generation);
    }
    const auto normalizedId = normalize_attachment_id(id);
    if (!is_safe_attachment_id(normalizedId)) {
        qWarning() << "AttachmentAsyncImageProvider: Unsafe attachment id=" << id;
        return new AttachmentImageResponse({}, {}, m_context, m_context->generation);
    }

    const auto path = m_context->path.isEmpty() ? QString() : QDir(m_context->path).filePath(normalizedId);
    return new AttachmentImageResponse(path, requestedSize, m_context, m_context->generation);
}

} // namespace zinc::ui

#include "AttachmentAsyncImageProvider.moc"
