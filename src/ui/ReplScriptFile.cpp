#include "ui/ReplScriptFile.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStringDecoder>
#include <QStringEncoder>
#include <QUrl>

namespace zinc::ui {

namespace {

QVariantMap failure(const QString& path, const QString& error) {
    return {{QStringLiteral("ok"), false}, {QStringLiteral("path"), path},
            {QStringLiteral("error"), error}};
}

}  // namespace

QString replScriptLocalPath(const QVariant& pathOrUrl) {
    QUrl url = pathOrUrl.metaType().id() == QMetaType::QUrl ? pathOrUrl.toUrl() : QUrl();
    if (url.isEmpty()) {
        const QString text = pathOrUrl.toString().trimmed();
        if (text.isEmpty()) {
            return {};
        }
        url = text.startsWith(QLatin1String("file:"), Qt::CaseInsensitive) ? QUrl(text)
                                                                          : QUrl::fromLocalFile(text);
    }
    if (!url.isLocalFile()) {
        return {};
    }
    return QDir::toNativeSeparators(url.toLocalFile());
}

QVariantMap saveReplScript(const QVariant& pathOrUrl, const QString& text) {
    const QString path = replScriptLocalPath(pathOrUrl);
    if (path.isEmpty()) {
        //: Error when saving or loading a REPL script and the chosen location is not a local file
        return failure(path, QCoreApplication::translate("SchemeReplController", "Choose a file on this device."));
    }
    QStringEncoder encoder(QStringEncoder::Utf8);
    const QByteArray bytes = encoder.encode(text);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        //: Error saving a REPL script; %1 is the file name, %2 the system's reason
        return failure(path, QCoreApplication::translate("SchemeReplController",
                                                         "Could not save %1: %2")
                                 .arg(QFileInfo(path).fileName(), file.errorString()));
    }
    return {{QStringLiteral("ok"), true}, {QStringLiteral("path"), path}, {QStringLiteral("error"), QString()}};
}

QVariantMap loadReplScript(const QVariant& pathOrUrl) {
    const QString path = replScriptLocalPath(pathOrUrl);
    if (path.isEmpty()) {
        return failure(path, QCoreApplication::translate("SchemeReplController", "Choose a file on this device."));
    }
    const QFileInfo info(path);
    const QString name = info.fileName();
    if (!info.isFile()) {
        //: Error loading a REPL script; %1 is the file name
        return failure(path, QCoreApplication::translate("SchemeReplController",
                                                         "%1 is not a regular file.").arg(name));
    }
    if (info.size() > kMaxReplScriptBytes) {
        //: Error loading a REPL script that is too large; %1 is the file name
        return failure(path, QCoreApplication::translate("SchemeReplController",
                                                         "%1 is larger than 1 MiB.").arg(name));
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        //: Error loading a REPL script; %1 is the file name, %2 the system's reason
        return failure(path, QCoreApplication::translate("SchemeReplController",
                                                         "Could not open %1: %2")
                                 .arg(name, file.errorString()));
    }
    const QByteArray bytes = file.read(kMaxReplScriptBytes + 1);
    if (bytes.size() > kMaxReplScriptBytes) {
        return failure(path, QCoreApplication::translate("SchemeReplController",
                                                         "%1 is larger than 1 MiB.").arg(name));
    }
    QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
    QString text = decoder.decode(bytes);
    if (decoder.hasError()) {
        //: Error loading a REPL script that is not UTF-8 text; %1 is the file name
        return failure(path, QCoreApplication::translate("SchemeReplController",
                                                         "%1 is not valid UTF-8 text.").arg(name));
    }
    if (text.startsWith(QChar(0xFEFF))) {
        text.remove(0, 1);
    }
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return {{QStringLiteral("ok"), true}, {QStringLiteral("path"), path},
            {QStringLiteral("text"), text}, {QStringLiteral("error"), QString()}};
}

QString replScriptSuffixForLanguage(const QString& fence, const QString& highlighter) {
    if (fence == QLatin1String("zinc-repl") || fence == QLatin1String("zinc-repl-gambit")
        || highlighter == QLatin1String("scheme")) {
        return QStringLiteral("scm");
    }
    if (highlighter == QLatin1String("python")) {
        return QStringLiteral("py");
    }
    return QStringLiteral("txt");
}

}  // namespace zinc::ui
