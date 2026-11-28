#include "extensions/PackageTrust.hpp"

#include <QByteArray>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>

#include <algorithm>

namespace zinc::extensions {

namespace {

using R = Result<QString, PackageError>;

PackageError error(const QString& code, const QString& message, const QString& path = {}) {
    return PackageError{code, message, path};
}

QString trustGroup() { return QStringLiteral("trust"); }            // i18n-ignore: settings group
QString interpreterGroup() { return QStringLiteral("interpreters"); }  // i18n-ignore: settings group

QString recordKey(const QString& group, const QString& packageId, const QString& providerId) {
    return group + QLatin1Char('/') + packageId + QLatin1Char('/') + providerId;
}

void feed(QCryptographicHash& hash, const QByteArray& bytes) {
    hash.addData(bytes);
    hash.addData(QByteArrayView("\0", 1));
}

}  // namespace

bool isIgnoredPackageEntry(const QString& name) {
    return name == QLatin1String("__pycache__") || name == QLatin1String(".DS_Store");
}

Result<QString, PackageError> packageContentHash(const QString& directory) {
    const QDir root(directory);
    if (!root.exists()) {
        return R::err(error(QStringLiteral("not-a-folder"), QStringLiteral("not a folder")));
    }
    struct Entry {
        QString relative;
        QFileInfo info;
    };
    QList<Entry> entries;
    QDirIterator it(root.path(), QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);  // links are listed, never followed
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        const QString relative = root.relativeFilePath(info.absoluteFilePath());
        const QStringList parts = relative.split(QLatin1Char('/'));
        if (std::any_of(parts.cbegin(), parts.cend(), isIgnoredPackageEntry)) {
            continue;
        }
        entries.append({relative, info});
        if (entries.size() > package_limits::kMaxFiles) {
            return R::err(error(QStringLiteral("too-many-files"),
                                QStringLiteral("more than %1 files and folders").arg(package_limits::kMaxFiles)));
        }
    }
    std::sort(entries.begin(), entries.end(),
              [](const Entry& a, const Entry& b) { return a.relative < b.relative; });

    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 total = 0;
    for (const Entry& e : std::as_const(entries)) {
        const QByteArray path = e.relative.toUtf8();
        if (e.info.isSymLink()) {
            feed(hash, "L");
            feed(hash, path);
            feed(hash, e.info.symLinkTarget().toUtf8());
        } else if (e.info.isDir()) {
            feed(hash, "D");
            feed(hash, path);
        } else if (e.info.isFile()) {
            if (e.info.size() > package_limits::kMaxFileBytes) {
                return R::err(error(QStringLiteral("file-too-large"), QStringLiteral("file is too large"), e.relative));
            }
            total += e.info.size();
            if (total > package_limits::kMaxTotalBytes) {
                return R::err(error(QStringLiteral("too-large"), QStringLiteral("package is too large")));
            }
            QFile file(e.info.absoluteFilePath());
            if (!file.open(QIODevice::ReadOnly)) {
                return R::err(error(QStringLiteral("unreadable"), QStringLiteral("cannot read the file"), e.relative));
            }
            feed(hash, "F");
            feed(hash, path);
            feed(hash, QByteArray::number(e.info.size()));
            feed(hash, e.info.isExecutable() ? "x" : "-");
            while (!file.atEnd()) {
                hash.addData(file.read(64 * 1024));
            }
            hash.addData(QByteArrayView("\0", 1));
        } else {
            feed(hash, "O");
            feed(hash, path);
        }
    }
    return R::ok(QString::fromLatin1(hash.result().toHex()));
}

QString trustKey(const QString& packageId, const QString& contentHash, const LaunchIdentity& launch) {
    const QJsonArray fields{QStringLiteral("zinc-trust-1"), packageId, contentHash, launch.providerId,
                            launch.command, QJsonArray::fromStringList(launch.args), launch.interpreter};
    const QByteArray canonical = QJsonDocument(fields).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex());
}

TrustState evaluateTrust(const QString& recordedKey, const QString& currentKey) {
    if (recordedKey.isEmpty()) {
        return TrustState::Untrusted;
    }
    return !currentKey.isEmpty() && recordedKey == currentKey ? TrustState::Trusted : TrustState::Changed;
}

QString trustSettingsPath(const QString& extensionsDir) {
    return QDir(extensionsDir).filePath(QStringLiteral("extensions.ini"));  // i18n-ignore: file name
}

QString readTrustRecord(const QString& extensionsDir, const QString& packageId, const QString& providerId) {
    const QSettings settings(trustSettingsPath(extensionsDir), QSettings::IniFormat);
    return settings.value(recordKey(trustGroup(), packageId, providerId)).toString();
}

void writeTrustRecord(const QString& extensionsDir, const QString& packageId, const QString& providerId,
                      const QString& key) {
    QDir().mkpath(extensionsDir);
    QSettings settings(trustSettingsPath(extensionsDir), QSettings::IniFormat);
    settings.setValue(recordKey(trustGroup(), packageId, providerId), key);
    settings.sync();
}

void clearTrustRecords(const QString& extensionsDir, const QString& packageId) {
    if (!QFileInfo::exists(trustSettingsPath(extensionsDir))) {
        return;
    }
    QSettings settings(trustSettingsPath(extensionsDir), QSettings::IniFormat);
    settings.remove(trustGroup() + QLatin1Char('/') + packageId);
    settings.sync();
}

void clearPackageRecords(const QString& extensionsDir, const QString& packageId) {
    if (!QFileInfo::exists(trustSettingsPath(extensionsDir))) {
        return;
    }
    QSettings settings(trustSettingsPath(extensionsDir), QSettings::IniFormat);
    settings.remove(trustGroup() + QLatin1Char('/') + packageId);
    settings.remove(interpreterGroup() + QLatin1Char('/') + packageId);
    settings.sync();
}

QString readInterpreter(const QString& extensionsDir, const QString& packageId, const QString& providerId) {
    const QSettings settings(trustSettingsPath(extensionsDir), QSettings::IniFormat);
    return settings.value(recordKey(interpreterGroup(), packageId, providerId)).toString();
}

void writeInterpreter(const QString& extensionsDir, const QString& packageId, const QString& providerId,
                      const QString& path) {
    QDir().mkpath(extensionsDir);
    QSettings settings(trustSettingsPath(extensionsDir), QSettings::IniFormat);
    const QString key = recordKey(interpreterGroup(), packageId, providerId);
    if (path.isEmpty()) {
        settings.remove(key);
    } else {
        settings.setValue(key, path);
    }
    settings.sync();
}

bool isUsableInterpreter(const QString& path) {
    const QFileInfo info(path);
    return !path.isEmpty() && info.isFile() && info.isExecutable();
}

}  // namespace zinc::extensions
