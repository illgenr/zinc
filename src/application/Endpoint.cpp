#include "application/Endpoint.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include <cerrno>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace zinc::application::endpoint {

namespace {
// Absolute path whose spelling does not change when the file or folders are created later: the deepest
// existing ancestor is canonicalised (resolving symlinks such as macOS /var -> /private/var), the rest
// is appended as written.
QString absolute(const QString& path) {
    if (path.isEmpty()) return {};
    QFileInfo info(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    QStringList rest;
    while (!info.exists() && !info.isRoot()) {
        rest.prepend(info.fileName());
        info = QFileInfo(info.absolutePath());
    }
    const auto base = info.canonicalFilePath().isEmpty() ? info.absoluteFilePath() : info.canonicalFilePath();
    return rest.isEmpty() ? base : QDir(base).filePath(rest.join(QLatin1Char('/')));
}
} // namespace

QString canonicalWorkspacePath(const QString& path) {
    return absolute(path);
}

bool hasConflictingSelectors(const ScopeInputs& inputs, QString* error) {
    if (!inputs.workspacePath.trimmed().isEmpty()
        && (!inputs.dbPath.trimmed().isEmpty() || !inputs.attachmentsDir.trimmed().isEmpty())) {
        if (error) {
            *error = QStringLiteral("ZINC_WORKSPACE_PATH cannot be combined with ZINC_DB_PATH or ZINC_ATTACHMENTS_DIR");
        }
        return true;
    }
    return false;
}

QString scopeKey(const ScopeInputs& in) {
    // Explicit workspace path (--workspace / ZINC_WORKSPACE_PATH) identifies one workspace folder.
    // Compatibility storage (--db / ZINC_DB_PATH) is identified by the database file itself, so the
    // profile directories do not matter and two profiles pointing at one file are one instance.
    // Workspace storage without an explicit path is identified by the profile, which names the
    // remembered workspace.
    QStringList parts;
    if (!in.workspacePath.trimmed().isEmpty()) {
        parts = QStringList{QStringLiteral("zinc-api-v1-workspace"), in.user, absolute(in.workspacePath)};
    } else if (in.dbPath.isEmpty()) {
        parts = QStringList{QStringLiteral("zinc-api-v1-profile"), in.user, in.configLocation, in.appName, absolute(in.attachmentsDir)};
    } else {
        parts = QStringList{QStringLiteral("zinc-api-v1-db"), in.user, absolute(in.dbPath), absolute(in.attachmentsDir)};
    }
    return QString::fromLatin1(QCryptographicHash::hash(parts.join(QLatin1Char('\n')).toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
}

ScopeInputs currentScopeInputs() {
    ScopeInputs in;
    in.user = qEnvironmentVariable("USER", qEnvironmentVariable("USERNAME"));
#ifdef Q_OS_UNIX
    if (in.user.isEmpty()) in.user = QString::number(::getuid());
#endif
    in.configLocation = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    in.appName = QCoreApplication::applicationName();
    in.dbPath = qEnvironmentVariable("ZINC_DB_PATH");
    in.attachmentsDir = qEnvironmentVariable("ZINC_ATTACHMENTS_DIR");
    in.workspacePath = qEnvironmentVariable("ZINC_WORKSPACE_PATH");
    return in;
}

QString runtimeDirectory() {
    const auto overridden = qEnvironmentVariable("ZINC_API_RUNTIME_DIR");
    if (!overridden.isEmpty()) return QDir(overridden).filePath(QStringLiteral("zinc-api"));
    auto base = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (base.isEmpty()) {
#ifdef Q_OS_UNIX
        base = QDir::temp().filePath(QStringLiteral("zinc-%1").arg(::getuid()));
#else
        base = QDir::tempPath();
#endif
    }
    return QDir(base).filePath(QStringLiteral("zinc-api"));
}

bool preparePrivateDirectory(const QString& path, QString* error) {
    const auto fail = [&](const QString& message) {
        if (error) *error = message;
        return false;
    };
#ifdef Q_OS_UNIX
    // Create parents normally, the final folder private. A parent such as /tmp stays as it is.
    const QFileInfo info(path);
    if (!QDir().mkpath(info.dir().absolutePath())) return fail(QStringLiteral("Cannot create ") + info.dir().absolutePath());
    const auto native = QFile::encodeName(path);
    if (::mkdir(native.constData(), 0700) != 0 && errno != EEXIST) return fail(QStringLiteral("Cannot create ") + path);
    struct stat st {};
    if (::lstat(native.constData(), &st) != 0) return fail(QStringLiteral("Cannot inspect ") + path);
    if (!S_ISDIR(st.st_mode)) return fail(path + QStringLiteral(" is not a directory"));
    if (st.st_uid != ::geteuid()) return fail(path + QStringLiteral(" belongs to another user"));
    if ((st.st_mode & 077) != 0) {
        if (::chmod(native.constData(), 0700) != 0) return fail(path + QStringLiteral(" is accessible to other users"));
    }
    return true;
#else
    if (!QDir().mkpath(path)) return fail(QStringLiteral("Cannot create ") + path);
    return true;
#endif
}

Paths pathsFor(const QString& directory, const QString& key) {
    Paths p;
    p.directory = directory;
#ifdef Q_OS_WIN
    p.socket = QStringLiteral("zinc-api-") + key;
#else
    p.socket = QDir(directory).filePath(QStringLiteral("a-") + key + QStringLiteral(".s"));
#endif
    p.claimLock = QDir(directory).filePath(QStringLiteral("a-") + key + QStringLiteral(".lock"));
    return p;
}

Paths controlPathsFor(const QString& directory, const QString& key) {
    Paths p;
    p.directory = directory;
#ifdef Q_OS_WIN
    p.socket = QStringLiteral("zinc-ctl-") + key;
#else
    p.socket = QDir(directory).filePath(QStringLiteral("c-") + key + QStringLiteral(".s"));
#endif
    p.claimLock = QDir(directory).filePath(QStringLiteral("a-") + key + QStringLiteral(".lock"));
    return p;
}

} // namespace zinc::application::endpoint
