#include "ui/Clipboard.hpp"
#include "ui/ClipboardTable.hpp"
#include "ui/UserProfileGui.hpp"

#include <QClipboard>
#include <QGuiApplication>
#include <QFile>
#include <QImage>
#include <QImageReader>
#include <QMimeData>
#include <QBuffer>
#include <QDebug>

#include <algorithm>
#include <optional>

#ifdef Q_OS_ANDROID
#include <QJniEnvironment>
#include <QJniObject>
#include <QtCore/qnativeinterface.h>
#endif

namespace zinc::ui {

Clipboard::Clipboard(QObject* parent)
    : QObject(parent) {
}

QString Clipboard::text() const {
    if (auto* clipboard = QGuiApplication::clipboard()) {
        return clipboard->text();
    }
    return {};
}

void Clipboard::setText(const QString& text) {
    if (auto* clipboard = QGuiApplication::clipboard()) {
        clipboard->setText(text);
    }
}

namespace {

constexpr auto kBlocksMimeType = "application/x-zinc-blocks";

} // namespace

void Clipboard::setBlocksMarkdown(const QString& markdown) {
    auto* clipboard = QGuiApplication::clipboard();
    if (!clipboard) return;
    auto* mime = new QMimeData;
    mime->setText(markdown);
    mime->setData(QString::fromLatin1(kBlocksMimeType), markdown.toUtf8());
    clipboard->setMimeData(mime);
}

QString Clipboard::blocksMarkdown() const {
    const auto* clipboard = QGuiApplication::clipboard();
    const auto* mime = clipboard ? clipboard->mimeData() : nullptr;
    if (!mime || !mime->hasFormat(QString::fromLatin1(kBlocksMimeType))) return {};
    return QString::fromUtf8(mime->data(QString::fromLatin1(kBlocksMimeType)));
}

namespace {

QVariantList rows_to_variant_list(const QList<QStringList>& rows) {
    QVariantList result;
    result.reserve(rows.size());
    for (const QStringList& row : rows) {
        result.append(row);
    }
    return result;
}

QList<QStringList> variant_list_to_rows(const QVariantList& rows) {
    QList<QStringList> result;
    result.reserve(rows.size());
    for (const QVariant& entry : rows) {
        QStringList cells;
        if (entry.canConvert<QStringList>() && entry.typeId() == QMetaType::QStringList) {
            cells = entry.toStringList();
        } else if (entry.canConvert<QVariantList>()) {
            const auto list = entry.toList();
            cells.reserve(list.size());
            for (const QVariant& cell : list) {
                cells.append(cell.toString());
            }
        } else {
            continue;
        }
        result.append(cells);
    }
    return result;
}

} // namespace

QString Clipboard::tableJson() const {
    const auto* clipboard = QGuiApplication::clipboard();
    const auto* mime = clipboard ? clipboard->mimeData() : nullptr;
    if (!mime) return {};

    if (mime->hasHtml()) {
        const auto parsed = clipboard_table::parse_html_table(mime->html());
        if (parsed.kind == clipboard_table::HtmlTableKind::MultiCell) {
            return clipboard_table::table_rows_to_json(parsed.rows);
        }
        if (parsed.kind == clipboard_table::HtmlTableKind::SingleCell) {
            return {};
        }
    }

    if (mime->hasText()) {
        if (const auto parsed = clipboard_table::parse_tsv_table(mime->text(), false)) {
            return clipboard_table::table_rows_to_json(*parsed);
        }
    }

    return {};
}

QVariantList Clipboard::tableRowsForCellPaste() const {
    const auto* clipboard = QGuiApplication::clipboard();
    const auto* mime = clipboard ? clipboard->mimeData() : nullptr;
    if (!mime) return {};

    if (mime->hasHtml()) {
        const auto parsed = clipboard_table::parse_html_table(mime->html());
        if (parsed.kind == clipboard_table::HtmlTableKind::MultiCell ||
            parsed.kind == clipboard_table::HtmlTableKind::SingleCell) {
            return rows_to_variant_list(parsed.rows);
        }
    }

    if (mime->hasText()) {
        if (const auto parsed = clipboard_table::parse_tsv_table(mime->text(), true)) {
            return rows_to_variant_list(*parsed);
        }
    }

    return {};
}

void Clipboard::setTableCells(const QVariantList& rows) {
    auto* clipboard = QGuiApplication::clipboard();
    if (!clipboard) return;
    const auto parsed = variant_list_to_rows(rows);
    if (parsed.isEmpty()) return;

    qsizetype totalCells = 0;
    for (const QStringList& row : parsed) {
        totalCells += row.size();
    }

    auto* mime = new QMimeData;
    mime->setText(clipboard_table::format_tsv_table(parsed));
    if (totalCells >= 2) {
        mime->setHtml(clipboard_table::format_html_table(parsed));
    }
    clipboard->setMimeData(mime);
}

namespace {

QImage downscale_image(QImage image, int maxDim) {
    if (image.isNull()) return image;
    if (maxDim <= 0) return image;
    const int w = image.width();
    const int h = image.height();
    if (w <= maxDim && h <= maxDim) return image;
    return image.scaled(maxDim, maxDim, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

QString image_to_data_url(const QImage& image) {
    if (image.isNull()) return {};

    const auto scaled = downscale_image(image, 1600);

    const bool alpha = scaled.hasAlphaChannel();
    const char* format = alpha ? "PNG" : "JPG";
    const QString mime = alpha ? QStringLiteral("image/png") : QStringLiteral("image/jpeg");

    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly)) return {};

    if (alpha) {
        if (!scaled.save(&buffer, format)) return {};
    } else {
        if (!scaled.save(&buffer, format, 85)) return {};
    }

    return QStringLiteral("data:%1;base64,%2")
        .arg(mime, QString::fromLatin1(bytes.toBase64()));
}

} // namespace

namespace {

std::optional<QImage> read_image_from_device(QIODevice& device) {
    QImageReader reader(&device);
    reader.setAutoTransform(true);
    const auto image = reader.read();
    if (image.isNull()) {
        if (!reader.errorString().isEmpty()) {
            qWarning() << "Clipboard: failed to decode image:" << reader.errorString();
        }
        return std::nullopt;
    }
    return image;
}

#ifdef Q_OS_ANDROID
std::optional<QByteArray> read_content_uri_bytes_android(const QString& uriString) {
    QJniObject context(QNativeInterface::QAndroidApplication::context());
    if (!context.isValid()) return std::nullopt;

    auto uri = QJniObject::callStaticObjectMethod(
        "android/net/Uri",
        "parse",
        "(Ljava/lang/String;)Landroid/net/Uri;",
        QJniObject::fromString(uriString).object<jstring>());
    if (!uri.isValid()) return std::nullopt;

    auto resolver = context.callObjectMethod(
        "getContentResolver",
        "()Landroid/content/ContentResolver;");
    if (!resolver.isValid()) return std::nullopt;

    auto inputStream = resolver.callObjectMethod(
        "openInputStream",
        "(Landroid/net/Uri;)Ljava/io/InputStream;",
        uri.object<jobject>());
    if (!inputStream.isValid()) return std::nullopt;

    QJniEnvironment env;
    constexpr int kChunkSize = 8192;
    auto buffer = env->NewByteArray(kChunkSize);
    if (!buffer) return std::nullopt;

    QByteArray out;
    for (;;) {
        const jint readCount = inputStream.callMethod<jint>("read", "([B)I", buffer);
        if (readCount <= 0) break;
        QByteArray chunk;
        chunk.resize(readCount);
        env->GetByteArrayRegion(buffer, 0, readCount, reinterpret_cast<jbyte*>(chunk.data()));
        out.append(chunk);
    }

    inputStream.callMethod<void>("close");
    env->DeleteLocalRef(buffer);

    if (out.isEmpty()) return std::nullopt;
    return out;
}

QString content_uri_mime_type_android(const QString& uriString) {
    QJniObject context(QNativeInterface::QAndroidApplication::context());
    if (!context.isValid()) return {};

    auto uri = QJniObject::callStaticObjectMethod(
        "android/net/Uri",
        "parse",
        "(Ljava/lang/String;)Landroid/net/Uri;",
        QJniObject::fromString(uriString).object<jstring>());
    if (!uri.isValid()) return {};

    auto resolver = context.callObjectMethod(
        "getContentResolver",
        "()Landroid/content/ContentResolver;");
    if (!resolver.isValid()) return {};

    const auto type = resolver.callObjectMethod(
        "getType",
        "(Landroid/net/Uri;)Ljava/lang/String;",
        uri.object<jobject>());
    return type.isValid() ? type.toString() : QString();
}

// Qt only reports clipboard URIs when the clip is described as text/uri-list, so an image
// copied from another app (described as image/*) never reaches QMimeData; read the clip directly.
QList<QUrl> primary_clip_uris_android() {
    QJniObject context(QNativeInterface::QAndroidApplication::context());
    if (!context.isValid()) return {};

    auto manager = context.callObjectMethod(
        "getSystemService",
        "(Ljava/lang/String;)Ljava/lang/Object;",
        QJniObject::fromString(QStringLiteral("clipboard")).object<jstring>());
    if (!manager.isValid()) return {};

    auto clip = manager.callObjectMethod("getPrimaryClip", "()Landroid/content/ClipData;");
    if (!clip.isValid()) return {};

    QList<QUrl> urls;
    const jint count = clip.callMethod<jint>("getItemCount", "()I");
    for (jint i = 0; i < count; ++i) {
        auto item = clip.callObjectMethod("getItemAt", "(I)Landroid/content/ClipData$Item;", i);
        if (!item.isValid()) continue;
        const auto uri = item.callObjectMethod("getUri", "()Landroid/net/Uri;");
        if (uri.isValid()) urls.append(QUrl(uri.toString()));
    }
    return urls;
}
#endif

std::optional<QImage> read_image_from_url(const QUrl& url) {
    if (!url.isValid()) return std::nullopt;

    if (url.isLocalFile()) {
        QImageReader reader(url.toLocalFile());
        reader.setAutoTransform(true);
        const auto image = reader.read();
        if (image.isNull()) {
            if (!reader.errorString().isEmpty()) {
                qWarning() << "Clipboard: failed to decode local image:" << reader.errorString();
            }
            return std::nullopt;
        }
        return image;
    }

    const auto asString = url.toString();
    QFile f(asString);
    if (f.open(QIODevice::ReadOnly)) {
        return read_image_from_device(f);
    }

#ifdef Q_OS_ANDROID
    if (url.scheme() == QStringLiteral("content")) {
        const auto bytes = read_content_uri_bytes_android(asString);
        if (!bytes) return std::nullopt;
        QBuffer buffer;
        buffer.setData(*bytes);
        if (!buffer.open(QIODevice::ReadOnly)) return std::nullopt;
        return read_image_from_device(buffer);
    }
#endif

    return std::nullopt;
}

bool is_image_url(const QUrl& url) {
    if (url.isLocalFile()) {
        return !QImageReader::imageFormat(url.toLocalFile()).isEmpty();
    }
#ifdef Q_OS_ANDROID
    if (url.scheme() == QStringLiteral("content")) {
        return content_uri_mime_type_android(url.toString()).startsWith(QStringLiteral("image/"));
    }
#endif
    return false;
}

QList<QUrl> clipboard_urls(const QMimeData& mime) {
    auto urls = mime.hasUrls() ? mime.urls() : QList<QUrl>{};
#ifdef Q_OS_ANDROID
    urls.append(primary_clip_uris_android());
#endif
    return urls;
}

// Some platforms (notably Android) never expose clipboard images as image data;
// a copied image arrives as a URL (content:// on Android) instead.
std::optional<QUrl> first_image_url(const QMimeData& mime) {
    const auto urls = clipboard_urls(mime);
    const auto it = std::find_if(urls.cbegin(), urls.cend(), is_image_url);
    if (it == urls.cend()) return std::nullopt;
    return *it;
}

} // namespace

bool Clipboard::hasImage() const {
    auto* clipboard = QGuiApplication::clipboard();
    if (!clipboard) return false;
    const auto* mime = clipboard->mimeData();
    if (!mime) return false;
    if (mime->hasHtml() &&
        clipboard_table::parse_html_table(mime->html()).kind !=
            clipboard_table::HtmlTableKind::None) {
        return false;
    }
    return mime->hasImage() || first_image_url(*mime).has_value();
}

QString Clipboard::saveClipboardImage() {
    auto* clipboard = QGuiApplication::clipboard();
    if (!clipboard) return {};
    const auto* mime = clipboard->mimeData();
    if (!mime) return {};

    if (mime->hasImage()) {
        return image_to_data_url(clipboard->image());
    }

    const auto url = first_image_url(*mime);
    if (!url) return {};
    const auto image = read_image_from_url(*url);
    if (!image) {
        qWarning() << "Clipboard: failed to read clipboard image url=" << *url;
        return {};
    }
    return image_to_data_url(*image);
}

QString Clipboard::importImageFile(const QUrl& fileUrl) {
    const auto image = read_image_from_url(fileUrl);
    if (!image) {
        qWarning() << "Clipboard: Failed to import image url=" << fileUrl;
        return {};
    }
    return image_to_data_url(*image);
}

QString Clipboard::importAvatarImage(const QUrl& fileUrl) {
    const auto image = read_image_from_url(fileUrl);
    if (!image) {
        qWarning() << "Clipboard: Failed to import avatar url=" << fileUrl;
        return {};
    }
    return user_profile::avatar_data_url(*image);
}

} // namespace zinc::ui
