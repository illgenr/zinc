#include <catch2/catch_test_macros.hpp>

#include <QClipboard>
#include <QColor>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QTemporaryDir>
#include <QUrl>

#include "ui/Clipboard.hpp"

namespace {

// Copied images can arrive as URLs rather than image data (on Android, content:// URIs).
void setClipboardUrls(const QList<QUrl>& urls) {
    auto* mime = new QMimeData();
    mime->setUrls(urls);
    QGuiApplication::clipboard()->setMimeData(mime);
}

QImage decodeDataUrl(const QString& dataUrl) {
    const auto comma = dataUrl.indexOf(QLatin1Char(','));
    if (comma < 0) return {};
    return QImage::fromData(QByteArray::fromBase64(dataUrl.mid(comma + 1).toLatin1()));
}

} // namespace

TEST_CASE("Clipboard: an image delivered as a URL can be pasted", "[clipboard]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("shot.png"));
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(Qt::cyan);
    REQUIRE(image.save(path, "PNG"));

    setClipboardUrls({QUrl::fromLocalFile(path)});

    zinc::ui::Clipboard clipboard;
    CHECK(clipboard.hasImage());
    const auto decoded = decodeDataUrl(clipboard.saveClipboardImage());
    CHECK(decoded.width() == 40);
    CHECK(decoded.height() == 30);
}

TEST_CASE("Clipboard: a non-image URL is not treated as an image", "[clipboard]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("notes.txt"));
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write("hello");
    file.close();

    setClipboardUrls({QUrl::fromLocalFile(path)});

    zinc::ui::Clipboard clipboard;
    CHECK_FALSE(clipboard.hasImage());
    CHECK(clipboard.saveClipboardImage().isEmpty());
}
