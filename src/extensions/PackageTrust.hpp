#pragma once

// Package content hashing and device-local trust records (plan/language-providers.md,
// milestone 3). An external REPL adapter runs with the user's privileges, so Zinc runs one only
// after the user explicitly trusted exactly what is installed: the package's ID, every file in
// it, and how the provider is launched (command, arguments, the interpreter the user chose or
// PATH resolved). Everything here is pure or touches only files; it never runs package code.

#include "core/result.hpp"

#include <QString>
#include <QStringList>

namespace zinc::extensions {

// Why a package folder could not be copied or hashed. `code` is stable; `message` is English
// diagnostics, `path` the package-relative file concerned (may be empty).
struct PackageError {
    QString code;     // "not-a-folder", "symlink", "special-file", "too-many-files", "too-large",
                      // "file-too-large", "unreadable", "invalid-package", "no-platform-entry",
                      // "copy-failed", "switch-failed", "folder-conflict", "not-found"
    QString message;
    QString path;
    bool operator==(const PackageError&) const = default;
};

// Bounds on a package, for copying and hashing alike.
namespace package_limits {
inline constexpr int kMaxFiles = 512;                         // entries, files and folders
inline constexpr qint64 kMaxFileBytes = 8 * 1024 * 1024;
inline constexpr qint64 kMaxTotalBytes = 32 * 1024 * 1024;
}  // namespace package_limits

// Names skipped by copying and hashing: caches an interpreter writes next to the sources.
bool isIgnoredPackageEntry(const QString& name);

// SHA-256 (hex) over every entry below `directory`, sorted by relative path: folders, file
// contents with size and executable bit, and the target text of links (links are never
// followed). Any added, removed, renamed or edited file changes it. Fails past the package
// limits or on an unreadable file. Reads files only.
Result<QString, PackageError> packageContentHash(const QString& directory);

// What a trust record is bound to for one provider.
struct LaunchIdentity {
    QString providerId;
    QString command;        // as in the manifest
    QStringList args;       // as in the manifest
    QString interpreter;    // resolved program of a bare command (PATH or the user's choice); empty
                            // for a package-relative command
    bool operator==(const LaunchIdentity&) const = default;
};

// Hex digest over the package ID, its content hash and the launch. Any difference changes it.
QString trustKey(const QString& packageId, const QString& contentHash, const LaunchIdentity& launch);

enum class TrustState {
    Untrusted,  // never trusted
    Trusted,    // recorded key equals the current one
    Changed,    // trusted before, but files or launch differ now
    Unverifiable,  // the package cannot be hashed (too large, unreadable): never trusted
};
TrustState evaluateTrust(const QString& recordedKey, const QString& currentKey);

// ---- Device-local records (extensions.ini next to the packages; never synced) -------------

QString trustSettingsPath(const QString& extensionsDir);

QString readTrustRecord(const QString& extensionsDir, const QString& packageId,
                        const QString& providerId);
void writeTrustRecord(const QString& extensionsDir, const QString& packageId,
                      const QString& providerId, const QString& key);
// Drops the package's trust records only (an update starts from the user's explicit yes);
// interpreter choices stay.
void clearTrustRecords(const QString& extensionsDir, const QString& packageId);
// Drops every record and interpreter choice of the package (removal).
void clearPackageRecords(const QString& extensionsDir, const QString& packageId);

// The interpreter the user chose for a provider; empty when none.
QString readInterpreter(const QString& extensionsDir, const QString& packageId,
                        const QString& providerId);
// An empty path clears the choice.
void writeInterpreter(const QString& extensionsDir, const QString& packageId,
                      const QString& providerId, const QString& path);

// An existing, executable regular file (after links resolve). Reads the filesystem only.
bool isUsableInterpreter(const QString& path);

}  // namespace zinc::extensions
