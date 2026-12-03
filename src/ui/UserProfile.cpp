#include "ui/UserProfile.hpp"

#include <QByteArray>
#include <QCryptographicHash>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QtEndian>

#include <cstring>

namespace zinc::ui::user_profile {

namespace {

const QString kPngDataUrlPrefix = QStringLiteral("data:image/png;base64,");

constexpr qsizetype kPngSignatureSize = 8;
constexpr qsizetype kChunkHeaderSize = 8;
constexpr qsizetype kChunkCrcSize = 4;
constexpr qsizetype kIhdrDataSize = 13;
constexpr qsizetype kMinPngWithIhdrSize =
    kPngSignatureSize + kChunkHeaderSize + kIhdrDataSize + kChunkCrcSize;

// Standard IEEE 802.3 CRC32 (ISO 3309) as used by PNG chunks.
quint32 crc32(const unsigned char* data, qsizetype len) {
    quint32 crc = 0xFFFFFFFFu;
    for (qsizetype i = 0; i < len; ++i) {
        crc ^= static_cast<quint32>(data[i]);
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

quint32 read_be32(const unsigned char* data) {
    return qFromBigEndian<quint32>(data);
}

bool is_valid_bit_depth(unsigned char bitDepth) {
    return bitDepth == 1 || bitDepth == 2 || bitDepth == 4 || bitDepth == 8 || bitDepth == 16;
}

bool is_valid_color_type(unsigned char colorType) {
    return colorType == 0 || colorType == 2 || colorType == 3 || colorType == 4 || colorType == 6;
}

bool is_valid_ihdr(const unsigned char* data) {
    if (read_be32(data + 8) != kIhdrDataSize) return false;
    if (std::memcmp(data + 12, "IHDR", 4) != 0) return false;
    if (crc32(data + 12, 4 + kIhdrDataSize) != read_be32(data + 29)) return false;

    const quint32 width = read_be32(data + 16);
    const quint32 height = read_be32(data + 20);
    if (width < 1 || width > static_cast<quint32>(kMaxAvatarSourceSize)) return false;
    if (height < 1 || height > static_cast<quint32>(kMaxAvatarSourceSize)) return false;

    const unsigned char bitDepth = data[24];
    const unsigned char colorType = data[25];
    const unsigned char compression = data[26];
    const unsigned char filter = data[27];
    const unsigned char interlace = data[28];

    return is_valid_bit_depth(bitDepth) && is_valid_color_type(colorType) && compression == 0
           && filter == 0 && (interlace == 0 || interlace == 1);
}

bool is_valid_png(const QByteArray& bytes) {
    static constexpr unsigned char kPngSignature[kPngSignatureSize] = {
        0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n',
    };
    if (bytes.size() < kMinPngWithIhdrSize) return false;

    const auto* data = reinterpret_cast<const unsigned char*>(bytes.constData());
    if (std::memcmp(data, kPngSignature, kPngSignatureSize) != 0) return false;
    if (!is_valid_ihdr(data)) return false;

    qsizetype offset = kMinPngWithIhdrSize;
    bool sawIend = false;
    while (offset < bytes.size()) {
        if (bytes.size() - offset < kChunkHeaderSize + kChunkCrcSize) return false;

        const quint32 chunkLength = read_be32(data + offset);
        const qsizetype remainingAfterHeader = bytes.size() - offset - (kChunkHeaderSize + kChunkCrcSize);
        if (static_cast<quint64>(chunkLength) > static_cast<quint64>(remainingAfterHeader)) {
            return false;
        }

        const qsizetype typeOffset = offset + 4;
        const qsizetype crcOffset = offset + kChunkHeaderSize + static_cast<qsizetype>(chunkLength);
        if (crc32(data + typeOffset, 4 + static_cast<qsizetype>(chunkLength)) != read_be32(data + crcOffset)) {
            return false;
        }

        offset = crcOffset + kChunkCrcSize;
        if (std::memcmp(data + typeOffset, "IEND", 4) == 0) {
            if (chunkLength != 0 || offset != bytes.size()) return false;
            sawIend = true;
            break;
        }
    }

    return sawIend;
}

} // namespace

QString sanitized_avatar_data_url(const QString& dataUrl) {
    if (!dataUrl.startsWith(kPngDataUrlPrefix) || dataUrl.size() > kMaxAvatarDataUrlLength) return {};
    const auto decoded = QByteArray::fromBase64Encoding(dataUrl.mid(kPngDataUrlPrefix.size()).toLatin1(),
                                                        QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded || !is_valid_png(*decoded)) return {};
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
