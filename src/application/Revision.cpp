#include "application/Revision.hpp"

#include <QByteArray>
#include <QCryptographicHash>

namespace zinc::application {

QString revisionFor(const QString& pageId, const QString& markdown) {
    QByteArray input("zinc-rev1");
    input.append('\0');
    input.append(pageId.toUtf8());
    input.append('\0');
    input.append(markdown.toUtf8());
    const auto digest = QCryptographicHash::hash(input, QCryptographicHash::Sha256).left(16).toHex();
    return QStringLiteral("r1-") + QString::fromLatin1(digest);
}

bool isWellFormedRevision(const QString& revision) {
    if (revision.isEmpty() || revision.size() > 128) return false;
    for (const auto ch : revision) {
        const auto u = ch.unicode();
        const bool ok = (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9')
            || u == '.' || u == '_' || u == '~' || u == '-';
        if (!ok) return false;
    }
    return true;
}

} // namespace zinc::application
