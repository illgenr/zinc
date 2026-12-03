#pragma once

// Where the application API of one Zinc storage instance listens, and how that is derived
// (docs/application-api.md section 8a). Pure naming plus the private-directory check; Qt Core only.

#include <QString>

namespace zinc::application::endpoint {

// Everything that makes one Zinc storage instance distinct. Two processes with equal inputs are the
// same instance, so at most one of them owns the endpoint.
struct ScopeInputs {
    QString user;            // OS user name
    QString configLocation;  // profile: QStandardPaths::AppConfigLocation (differs per HOME/XDG_CONFIG_HOME)
    QString appName;
    QString dbPath;          // ZINC_DB_PATH / --db (compatibility storage); empty for the workspace profile
    QString attachmentsDir;  // ZINC_ATTACHMENTS_DIR; empty when unset
    QString workspacePath;   // ZINC_WORKSPACE_PATH / --workspace; empty when unset
};

// Canonical absolute workspace path whose spelling does not change when folders are created later.
[[nodiscard]] QString canonicalWorkspacePath(const QString& path);

// True when workspacePath is combined with compatibility storage selectors (dbPath or attachmentsDir).
[[nodiscard]] bool hasConflictingSelectors(const ScopeInputs& inputs, QString* error = nullptr);

// Hex digest naming the instance. dbPath, attachmentsDir, and workspacePath are compared as absolute paths.
[[nodiscard]] QString scopeKey(const ScopeInputs& inputs);

// Scope of the running process (reads the environment and QStandardPaths).
[[nodiscard]] ScopeInputs currentScopeInputs();

// Directory for the sockets and ownership locks: $ZINC_API_RUNTIME_DIR, else the user's runtime
// directory (XDG_RUNTIME_DIR, macOS per-user TMPDIR), else a per-user directory under the temp dir.
// Always a private subfolder "zinc-api".
[[nodiscard]] QString runtimeDirectory();

// Creates the directory when missing (mode 0700) and verifies, on Unix, that it is a real directory
// owned by this user with no group or other access. False with `error` set otherwise.
[[nodiscard]] bool preparePrivateDirectory(const QString& path, QString* error);

struct Paths {
    QString directory;
    QString socket;     // QLocalServer full name (Unix: a socket file path; Windows: a pipe name)
    QString claimLock;  // ownership lock file
};
[[nodiscard]] Paths pathsFor(const QString& directory, const QString& scopeKey);
[[nodiscard]] Paths controlPathsFor(const QString& directory, const QString& scopeKey);

} // namespace zinc::application::endpoint
