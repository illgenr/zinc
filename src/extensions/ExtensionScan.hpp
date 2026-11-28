#pragma once

// Discovers extension packages in the profile's extensions folder. Reads only manifest.json
// and checks the entry file's presence and size; never evaluates extension code.

#include "extensions/ExtensionManifest.hpp"

#include <QList>
#include <QString>

#include <optional>

namespace zinc::extensions {

struct ScannedExtension {
    QString folderName;  // directory name inside the extensions folder
    QString folderPath;  // absolute path
    std::optional<Manifest> manifest;  // set when manifest.json parsed and validated
    ManifestIssues issues;  // empty iff the package is usable

    bool valid() const { return manifest.has_value() && issues.isEmpty(); }
};

// Scans one package folder the same way (manifest, entry file, limits). Used to validate a
// staged install before it goes live.
ScannedExtension scanExtensionFolder(const QString& folderPath);

// One entry per non-hidden subdirectory, sorted by folder name. Folders that are symlinks,
// lack a regular manifest.json or entry file, exceed the size limits, or repeat an earlier
// folder's package ID carry issues instead of being skipped, so the UI can explain them.
QList<ScannedExtension> scanExtensionsDirectory(const QString& directory);

}  // namespace zinc::extensions
