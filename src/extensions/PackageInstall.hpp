#pragma once

// Installing a package from a folder (plan/language-providers.md, milestone 3). A pure,
// filesystem-only core: nothing here runs package code.
//
//   stagePackage   copies the regular files of the chosen folder into a hidden staging folder
//                  inside the extensions folder ("<dir>/.staging-<random>", skipped by the
//                  scan), validates the staged copy (manifest, entry files, a launch for this
//                  platform, package-relative files present) and describes what would run.
//   activateStaged switches the staged copy live under "<dir>/<packageId>" by renames. A
//                  previous version of the package is moved aside first and restored when any
//                  step fails, so the working version survives every failure.
//   discardStaged  deletes a staged copy that was not confirmed.
//   cleanupInstallLeftovers  after a crash: removes stale staging and removal folders and
//                  restores a moved-aside version whose replacement never arrived.
//
// Files are copied only from the staged copy that was validated and shown to the user, never
// from the source again, so what is installed is what was previewed.

#include "extensions/ExtensionManifest.hpp"
#include "extensions/PackageTrust.hpp"
#include "extensions/ReplProviders.hpp"

#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <optional>

namespace zinc::extensions {

// What one REPL provider or language service would launch on this platform.
struct ProviderPreview {
    QString providerId;
    QString label;
    QString command;            // as in the manifest ("python3", "bin/adapter")
    QStringList args;
    bool hasEntry = false;      // the manifest has a launch for this platform
    bool needsInterpreter = false;  // bare command: an interpreter found on PATH or chosen by the user
    QString interpreterFound;   // resolved path of that interpreter, empty when not found
    QStringList fences;         // language services only: the REPL fences it serves
};

struct PackagePreview {
    QString id;
    QString name;
    QString version;
    QString description;
    int commandCount = 0;
    QVector<ProviderPreview> providers;
    QVector<ProviderPreview> services;  // contributes.languageServices (providerId = service ID)
};

// Pure: the preview of `manifest` on `platformKey`, looking bare commands up with `findOnPath`.
PackagePreview previewPackage(const Manifest& manifest, const QString& platformKey,
                              const FindOnPath& findOnPath);

struct StagedPackage {
    QString extensionsDir;
    QString stagingPath;
    QString targetPath;         // "<extensionsDir>/<packageId>"
    Manifest manifest;
    QString contentHash;        // of the staged copy
    PackagePreview preview;
    QStringList replacedFolders;  // existing folders of the same package ID, replaced on activation
    QString replacedVersion;      // version being replaced, empty for a new install
};

// The filesystem operations activation uses, replaceable in tests to inject failures.
struct InstallFileOps {
    std::function<bool(const QString& from, const QString& to)> rename;
    std::function<bool(const QString& path)> removeTree;
};
InstallFileOps defaultInstallFileOps();

Result<StagedPackage, PackageError> stagePackage(const QString& sourceFolder, const QString& extensionsDir,
                                                 const QString& platformKey, const FindOnPath& findOnPath);

// Returns the live package folder. On failure nothing changed.
Result<QString, PackageError> activateStaged(const StagedPackage& staged,
                                             const InstallFileOps& ops = defaultInstallFileOps());
void discardStaged(const StagedPackage& staged);

// Deletes the installed folder `folderPath` (inside `extensionsDir`): moved aside first, then
// removed, so a crash never leaves a half-deleted package that scans as valid.
std::optional<PackageError> removeInstalledPackage(const QString& extensionsDir, const QString& folderPath,
                                                   const InstallFileOps& ops = defaultInstallFileOps());

// Number of leftovers cleaned or restored. `keepStaging` names staging folders still in use.
int cleanupInstallLeftovers(const QString& extensionsDir, const QStringList& keepStaging = {});

}  // namespace zinc::extensions
