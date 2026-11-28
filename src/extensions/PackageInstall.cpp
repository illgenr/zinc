#include "extensions/PackageInstall.hpp"

#include "extensions/ExtensionScan.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QUuid>

#include <algorithm>

namespace zinc::extensions {

namespace {

using Staged = Result<StagedPackage, PackageError>;

PackageError err(const QString& code, const QString& message, const QString& path = {}) {
    return PackageError{code, message, path};
}

QString randomSuffix() {
    return QUuid::createUuid().toString(QUuid::Id128).left(10);
}

QString stagingName() { return QStringLiteral(".staging-") + randomSuffix(); }
QString asideName(const QString& id) { return QStringLiteral(".old-") + id + QLatin1Char('~') + randomSuffix(); }
QString removingName(const QString& name) {
    return QStringLiteral(".removing-") + name + QLatin1Char('~') + randomSuffix();
}

bool removeTreeDefault(const QString& path) {
    const QFileInfo info(path);
    if (info.isSymLink() || info.isFile()) {
        return QFile::remove(path);
    }
    return QDir(path).removeRecursively();
}

struct SourceEntry {
    QString relative;
    QFileInfo info;
};

// Every entry of `source` that would be copied, or why the folder cannot be installed. Rejects
// links and special files; the copy only starts when this passes.
Result<QList<SourceEntry>, PackageError> collectSource(const QString& source) {
    using R = Result<QList<SourceEntry>, PackageError>;
    const QDir root(source);
    QList<SourceEntry> entries;
    qint64 total = 0;
    QDirIterator it(root.path(), QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);  // never follows links
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        const QString relative = root.relativeFilePath(info.absoluteFilePath());
        const QStringList parts = relative.split(QLatin1Char('/'));
        if (std::any_of(parts.cbegin(), parts.cend(), isIgnoredPackageEntry)) {
            continue;
        }
        if (info.isSymLink()) {
            return R::err(err(QStringLiteral("symlink"), QStringLiteral("links are not allowed in a package"), relative));
        }
        if (!info.isDir() && !info.isFile()) {
            return R::err(err(QStringLiteral("special-file"), QStringLiteral("not a regular file"), relative));
        }
        if (info.isFile()) {
            if (info.size() > package_limits::kMaxFileBytes) {
                return R::err(err(QStringLiteral("file-too-large"), QStringLiteral("file is too large"), relative));
            }
            total += info.size();
            if (total > package_limits::kMaxTotalBytes) {
                return R::err(err(QStringLiteral("too-large"), QStringLiteral("package is too large")));
            }
        }
        entries.append({relative, info});
        if (entries.size() > package_limits::kMaxFiles) {
            return R::err(err(QStringLiteral("too-many-files"),
                              QStringLiteral("more than %1 files and folders").arg(package_limits::kMaxFiles)));
        }
    }
    return R::ok(std::move(entries));
}

std::optional<PackageError> copyEntries(const QList<SourceEntry>& entries, const QString& target) {
    const QDir out(target);
    for (const SourceEntry& e : entries) {
        const QString destination = out.filePath(e.relative);
        if (e.info.isDir()) {
            if (!QDir().mkpath(destination)) {
                return err(QStringLiteral("copy-failed"), QStringLiteral("cannot create the folder"), e.relative);
            }
            continue;
        }
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())
            || !QFile::copy(e.info.absoluteFilePath(), destination)) {
            return err(QStringLiteral("copy-failed"), QStringLiteral("cannot copy the file"), e.relative);
        }
    }
    return std::nullopt;
}

// The staged copy parsed, every file it names present, a launch (or commands) for this platform.
Result<Manifest, PackageError> validateStaged(const QString& staging, const QString& platformKey) {
    using R = Result<Manifest, PackageError>;
    const ScannedExtension scanned = scanExtensionFolder(staging);
    if (!scanned.valid()) {
        const ManifestIssue issue = scanned.issues.isEmpty()
            ? ManifestIssue{QStringLiteral("invalid"), QString(), QStringLiteral("invalid package")}
            : scanned.issues.first();
        return R::err(err(QStringLiteral("invalid-package"), issue.message, issue.path));
    }
    const Manifest& manifest = *scanned.manifest;
    bool anyLaunch = false;
    for (const ReplContribution& repl : manifest.contributes.repls) {
        if (!repl.entry.contains(platformKey)) {
            continue;
        }
        anyLaunch = true;
        // Bare commands resolve at launch; here only the package's own files must exist.
        const auto resolved = resolveReplLaunch(repl.entry.value(platformKey), staging,
                                                [](const QString&) { return QStringLiteral("-"); });
        if (resolved.is_err()) {
            const ProviderAvailability why = resolved.unwrap_err();
            return R::err(err(QStringLiteral("invalid-package"),
                              QStringLiteral("provider %1: file %2 is missing or not usable").arg(repl.id, why.detail),
                              why.detail));
        }
    }
    for (const LanguageServiceContribution& service : manifest.contributes.languageServices) {
        if (!service.entry.contains(platformKey)) {
            continue;
        }
        anyLaunch = true;
        const auto resolved = resolveReplLaunch(service.entry.value(platformKey), staging,
                                                [](const QString&) { return QStringLiteral("-"); });
        if (resolved.is_err()) {
            const ProviderAvailability why = resolved.unwrap_err();
            return R::err(err(QStringLiteral("invalid-package"),
                              QStringLiteral("language service %1: file %2 is missing or not usable").arg(service.id, why.detail),
                              why.detail));
        }
    }
    if (manifest.commands.isEmpty() && !anyLaunch) {
        return R::err(err(QStringLiteral("no-platform-entry"),
                          QStringLiteral("the package has nothing to run on this system (%1)").arg(platformKey)));
    }
    return R::ok(manifest);
}

}  // namespace

InstallFileOps defaultInstallFileOps() {
    return InstallFileOps{
        [](const QString& from, const QString& to) { return QDir().rename(from, to); },
        removeTreeDefault,
    };
}

PackagePreview previewPackage(const Manifest& manifest, const QString& platformKey, const FindOnPath& findOnPath) {
    PackagePreview preview;
    preview.id = manifest.id;
    preview.name = manifest.name;
    preview.version = manifest.version;
    preview.description = manifest.description;
    preview.commandCount = static_cast<int>(manifest.commands.size());
    for (const ReplContribution& repl : manifest.contributes.repls) {
        ProviderPreview p;
        p.providerId = repl.id;
        p.label = repl.label;
        if (repl.entry.contains(platformKey)) {
            const ReplLaunchSpec launch = repl.entry.value(platformKey);
            p.hasEntry = true;
            p.command = launch.command;
            p.args = launch.args;
            p.needsInterpreter = !isPackageRelativeCommand(launch.command);
            if (p.needsInterpreter && findOnPath) {
                p.interpreterFound = findOnPath(launch.command);
            }
        }
        preview.providers.append(p);
    }
    for (const LanguageServiceContribution& service : manifest.contributes.languageServices) {
        ProviderPreview p;
        p.providerId = service.id;
        p.label = service.label;
        p.fences = service.fences;
        if (service.entry.contains(platformKey)) {
            const ReplLaunchSpec launch = service.entry.value(platformKey);
            p.hasEntry = true;
            p.command = launch.command;
            p.args = launch.args;
            p.needsInterpreter = !isPackageRelativeCommand(launch.command);
            if (p.needsInterpreter && findOnPath) {
                p.interpreterFound = findOnPath(launch.command);
            }
        }
        preview.services.append(p);
    }
    return preview;
}

Result<StagedPackage, PackageError> stagePackage(const QString& sourceFolder, const QString& extensionsDir,
                                                 const QString& platformKey, const FindOnPath& findOnPath) {
    if (!QFileInfo(sourceFolder).isDir()) {
        return Staged::err(err(QStringLiteral("not-a-folder"), QStringLiteral("not a folder")));
    }
    auto collected = collectSource(sourceFolder);
    if (collected.is_err()) {
        return Staged::err(collected.unwrap_err());
    }
    if (!QDir().mkpath(extensionsDir)) {
        return Staged::err(err(QStringLiteral("copy-failed"), QStringLiteral("cannot create the extensions folder")));
    }
    const QString staging = QDir(extensionsDir).filePath(stagingName());
    const auto cleanup = [&] { removeTreeDefault(staging); };
    if (!QDir().mkpath(staging)) {
        return Staged::err(err(QStringLiteral("copy-failed"), QStringLiteral("cannot create a staging folder")));
    }
    if (const auto failure = copyEntries(collected.unwrap(), staging)) {
        cleanup();
        return Staged::err(*failure);
    }
    auto manifest = validateStaged(staging, platformKey);
    if (manifest.is_err()) {
        cleanup();
        return Staged::err(manifest.unwrap_err());
    }
    auto hash = packageContentHash(staging);
    if (hash.is_err()) {
        cleanup();
        return Staged::err(hash.unwrap_err());
    }

    StagedPackage staged;
    staged.extensionsDir = extensionsDir;
    staged.stagingPath = staging;
    staged.manifest = std::move(manifest).unwrap();
    staged.contentHash = std::move(hash).unwrap();
    staged.targetPath = QDir(extensionsDir).filePath(staged.manifest.id);
    staged.preview = previewPackage(staged.manifest, platformKey, findOnPath);
    for (const ScannedExtension& existing : scanExtensionsDirectory(extensionsDir)) {
        const bool same = existing.manifest && existing.manifest->id == staged.manifest.id;
        if (same) {
            staged.replacedFolders.append(existing.folderPath);
            if (staged.replacedVersion.isEmpty()) {
                staged.replacedVersion = existing.manifest->version;
            }
        } else if (QFileInfo(existing.folderPath) == QFileInfo(staged.targetPath)) {
            cleanup();
            return Staged::err(err(QStringLiteral("folder-conflict"),
                                   QStringLiteral("the folder %1 already holds another package").arg(existing.folderName)));
        }
    }
    return Staged::ok(std::move(staged));
}

Result<QString, PackageError> activateStaged(const StagedPackage& staged, const InstallFileOps& ops) {
    using R = Result<QString, PackageError>;
    if (!QFileInfo(staged.stagingPath).isDir()) {
        return R::err(err(QStringLiteral("switch-failed"), QStringLiteral("the staged copy is gone")));
    }
    struct Moved { QString original; QString aside; };
    QList<Moved> moved;
    const auto restore = [&] {
        for (auto it = moved.rbegin(); it != moved.rend(); ++it) {
            ops.rename(it->aside, it->original);
        }
    };
    for (const QString& folder : staged.replacedFolders) {
        const QString aside = QDir(staged.extensionsDir).filePath(asideName(staged.manifest.id));
        if (!ops.rename(folder, aside)) {
            restore();
            return R::err(err(QStringLiteral("switch-failed"), QStringLiteral("cannot move the installed version aside")));
        }
        moved.append({folder, aside});
    }
    if (!ops.rename(staged.stagingPath, staged.targetPath)) {
        restore();
        return R::err(err(QStringLiteral("switch-failed"), QStringLiteral("cannot put the new version in place")));
    }
    for (const Moved& m : std::as_const(moved)) {
        ops.removeTree(m.aside);  // best effort; a leftover is cleaned at the next start
    }
    return R::ok(staged.targetPath);
}

void discardStaged(const StagedPackage& staged) {
    if (!staged.stagingPath.isEmpty()) {
        removeTreeDefault(staged.stagingPath);
    }
}

std::optional<PackageError> removeInstalledPackage(const QString& extensionsDir, const QString& folderPath,
                                                   const InstallFileOps& ops) {
    const QFileInfo folder(folderPath);
    const QString name = folder.fileName();
    if (name.isEmpty() || name.startsWith(QLatin1Char('.'))
        || QFileInfo(folder.absolutePath()).canonicalFilePath() != QFileInfo(extensionsDir).canonicalFilePath()
        || (!folder.isDir() && !folder.isSymLink())) {
        return err(QStringLiteral("not-found"), QStringLiteral("not a package folder of this profile"));
    }
    const QString aside = QDir(extensionsDir).filePath(removingName(name));
    if (!ops.rename(folderPath, aside)) {
        return err(QStringLiteral("switch-failed"), QStringLiteral("cannot remove the package folder"));
    }
    ops.removeTree(aside);  // best effort; a leftover is deleted at the next start
    return std::nullopt;
}

int cleanupInstallLeftovers(const QString& extensionsDir, const QStringList& keepStaging) {
    const QDir dir(extensionsDir);
    if (!dir.exists()) {
        return 0;
    }
    int handled = 0;
    const QFileInfoList hidden = dir.entryInfoList(
        QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot | QDir::System, QDir::Name);
    for (const QFileInfo& info : hidden) {
        const QString name = info.fileName();
        if (name.startsWith(QLatin1String(".staging-"))) {
            if (!keepStaging.contains(info.absoluteFilePath()) && removeTreeDefault(info.absoluteFilePath())) {
                ++handled;
            }
        } else if (name.startsWith(QLatin1String(".removing-"))) {
            if (removeTreeDefault(info.absoluteFilePath())) {
                ++handled;
            }
        } else if (name.startsWith(QLatin1String(".old-"))) {
            // ".old-<id>~<random>": the version a replacement moved aside. When the new version
            // never arrived the folder is the working package: put it back.
            const QString id = name.mid(5, name.lastIndexOf(QLatin1Char('~')) - 5);
            const QString target = dir.filePath(id);
            if (!id.isEmpty() && !QFileInfo::exists(target)) {
                if (QDir().rename(info.absoluteFilePath(), target)) {
                    ++handled;
                }
            } else if (removeTreeDefault(info.absoluteFilePath())) {
                ++handled;
            }
        }
    }
    return handled;
}

}  // namespace zinc::extensions
