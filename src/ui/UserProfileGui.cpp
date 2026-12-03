#include "ui/UserProfileGui.hpp"

#include <QBuffer>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>

namespace zinc::ui::user_profile {

namespace {

const QString kPngDataUrlPrefix = QStringLiteral("data:image/png;base64,");

} // namespace

QImage avatar_image(const QImage& source) {
    if (source.isNull()) return {};
    const int side = std::min(source.width(), source.height());
    const QRect crop((source.width() - side) / 2, (source.height() - side) / 2, side, side);
    const auto scaled = source.copy(crop).scaled(kAvatarSize, kAvatarSize,
                                                 Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

    QImage result(kAvatarSize, kAvatarSize, QImage::Format_ARGB32_Premultiplied);
    result.fill(Qt::transparent);
    QPainter painter(&result);
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath circle;
    circle.addEllipse(QRectF(0, 0, kAvatarSize, kAvatarSize));
    painter.setClipPath(circle);
    painter.drawImage(0, 0, scaled);
    painter.end();
    return result;
}

QString avatar_data_url(const QImage& source) {
    const auto image = avatar_image(source);
    if (image.isNull()) return {};
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) return {};
    return kPngDataUrlPrefix + QString::fromLatin1(bytes.toBase64());
}

} // namespace zinc::ui::user_profile
