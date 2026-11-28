#include "extensions/ExtensionScan.hpp"

#include "extensions/ExtensionProtocol.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>

#include <algorithm>

namespace zinc::extensions {

namespace {

ManifestIssue fileIssue(const QString& code, const QString& file, const QString& message) {
    return ManifestIssue{code, file, message};
}

// A regular file inside the folder, not a link, within `maxBytes`.
std::optional<ManifestIssue> checkRegularFile(const QFileInfo& info, const QString& name,
                                              qsizetype maxBytes) {
    if (info.isSymLink()) {
        return fileIssue(QStringLiteral("symlink"), name, QStringLiteral("must not be a link"));
    }
    if (!info.exists()) {
        return fileIssue(QStringLiteral("missing-file"), name, QStringLiteral("file is missing"));
    }
    if (!info.isFile()) {
        return fileIssue(QStringLiteral("not-a-file"), name, QStringLiteral("must be a regular file"));
    }
    if (info.size() > maxBytes) {
        return fileIssue(QStringLiteral("too-large"), name,
                         QStringLiteral("file is larger than %1 KiB").arg(maxBytes / 1024));
    }
    return std::nullopt;
}

ScannedExtension scanFolder(const QFileInfo& folder) {
    ScannedExtension out;
    out.folderName = folder.fileName();
    out.folderPath = folder.absoluteFilePath();
    if (folder.isSymLink()) {
        out.issues.append(fileIssue(QStringLiteral("symlink"), out.folderName,
                                    QStringLiteral("extension folders must not be links")));
        return out;
    }
    const QDir dir(out.folderPath);
    const QString manifestName = QStringLiteral("manifest.json");
    if (auto issue = checkRegularFile(QFileInfo(dir.filePath(manifestName)), manifestName,
                                      kMaxManifestBytes)) {
        out.issues.append(*issue);
        return out;
    }
    QFile file(dir.filePath(manifestName));
    if (!file.open(QIODevice::ReadOnly)) {
        out.issues.append(fileIssue(QStringLiteral("unreadable"), manifestName,
                                    QStringLiteral("cannot read the file")));
        return out;
    }
    auto parsed = parseManifest(file.read(kMaxManifestBytes + 1));
    if (parsed.is_err()) {
        out.issues = parsed.unwrap_err();
        return out;
    }
    out.manifest = std::move(parsed).unwrap();
    const QString entry = out.manifest->entry;
    // A provider-only package (manifest API 2) has no Scheme entry.
    if (!entry.isEmpty()) {
        if (auto issue = checkRegularFile(QFileInfo(dir.filePath(entry)), entry,
                                          limits::kMaxSourceBytes)) {
            out.issues.append(*issue);
        }
    }
    return out;
}

}  // namespace

ScannedExtension scanExtensionFolder(const QString& folderPath) {
    return scanFolder(QFileInfo(folderPath));
}

QList<ScannedExtension> scanExtensionsDirectory(const QString& directory) {
    const QDir dir(directory);
    if (directory.isEmpty() || !dir.exists()) {
        return {};
    }
    // QDir::System keeps broken links visible so they are reported, not silently dropped.
    const QFileInfoList folders =
        dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::System, QDir::Name);
    QList<ScannedExtension> out;
    QSet<QString> seenIds;
    for (const QFileInfo& folder : folders) {
        if (folder.fileName().startsWith(QLatin1Char('.'))) {
            continue;  // staging and hidden folders
        }
        if (!folder.isDir() && !folder.isSymLink()) {
            continue;
        }
        ScannedExtension scanned = scanFolder(folder);
        if (scanned.manifest) {
            const QString& id = scanned.manifest->id;
            if (seenIds.contains(id)) {
                scanned.issues.append(ManifestIssue{
                    QStringLiteral("duplicate-id"), QStringLiteral("$.id"),
                    QStringLiteral("another folder already provides %1").arg(id)});
            }
            seenIds.insert(id);
        }
        out.append(std::move(scanned));
    }
    // Two packages with one ID would derive the same provider fences, so neither may register
    // its REPLs: the earlier folder is listed with the problem too (only when it has REPLs; a
    // command-only package keeps working as before).
    for (ScannedExtension& first : out) {
        if (!first.manifest
            || (first.manifest->contributes.repls.isEmpty() && first.manifest->contributes.languageServices.isEmpty())) {
            continue;
        }
        const bool repeated = std::any_of(out.cbegin(), out.cend(), [&](const ScannedExtension& other) {
            return &other != &first && other.manifest && other.manifest->id == first.manifest->id;
        });
        const bool flagged = std::any_of(first.issues.cbegin(), first.issues.cend(),
                                         [](const ManifestIssue& i) { return i.code == QLatin1String("duplicate-id"); });
        if (repeated && !flagged) {
            first.issues.append(ManifestIssue{
                QStringLiteral("duplicate-id"), QStringLiteral("$.id"),
                QStringLiteral("another folder also provides %1; its REPL providers and language services are not registered")
                    .arg(first.manifest->id)});
        }
    }
    return out;
}

}  // namespace zinc::extensions
