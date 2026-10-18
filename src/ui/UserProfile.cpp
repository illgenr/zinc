#include "ui/UserProfile.hpp"

#include <QBuffer>
#include <QCryptographicHash>
#include <QPainter>
#include <QPainterPath>
#include <QRandomGenerator>
#include <QRegularExpression>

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

QString sanitized_avatar_data_url(const QString& dataUrl) {
    if (!dataUrl.startsWith(kPngDataUrlPrefix) || dataUrl.size() > kMaxAvatarDataUrlLength) return {};
    const auto decoded = QByteArray::fromBase64Encoding(dataUrl.mid(kPngDataUrlPrefix.size()).toLatin1(),
                                                        QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded) return {};
    const auto image = QImage::fromData(*decoded, "PNG");
    if (image.isNull() || image.width() > kMaxAvatarSourceSize || image.height() > kMaxAvatarSourceSize) {
        return {};
    }
    return dataUrl;
}

QString avatar_hash(const QString& dataUrl) {
    if (dataUrl.isEmpty()) return {};
    return QString::fromLatin1(
        QCryptographicHash::hash(dataUrl.toLatin1(), QCryptographicHash::Sha256).toHex().left(32));
}

QString sanitized_profile_color(const QString& color) {
    static const QRegularExpression hexColor(QStringLiteral("^#[0-9a-fA-F]{6}$"));
    const auto trimmed = color.trimmed();
    return hexColor.match(trimmed).hasMatch() ? trimmed.toLower() : QString();
}

QStringList color_palette() {
    return {
        QStringLiteral("#e05d5d"), QStringLiteral("#e8894a"), QStringLiteral("#d4a72c"),
        QStringLiteral("#5fa84f"), QStringLiteral("#2e9e8f"), QStringLiteral("#3a8fd6"),
        QStringLiteral("#5b6ee1"), QStringLiteral("#8c5bd6"), QStringLiteral("#c955b0"),
        QStringLiteral("#7a8794"),
    };
}

QString random_profile_color() {
    const auto palette = color_palette();
    return palette.at(QRandomGenerator::global()->bounded(static_cast<int>(palette.size())));
}

QString fallback_profile_color(const QString& seed) {
    const auto palette = color_palette();
    const auto hash = QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha1);
    return palette.at(static_cast<unsigned char>(hash.at(0)) % palette.size());
}

} // namespace zinc::ui::user_profile
