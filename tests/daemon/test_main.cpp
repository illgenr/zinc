#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <catch2/catch_session.hpp>

int main(int argc, char** argv) {
    // Ensure TMPDIR is canonical (e.g. macOS /var -> /private/var) before creating temporary dirs
    // so local Unix socket paths and canonical workspace paths stay consistent.
    const QString canonicalTmp = QDir(QDir::tempPath()).canonicalPath();
    if (!canonicalTmp.isEmpty()) {
        qputenv("TMPDIR", canonicalTmp.toUtf8());
    }

    // Isolate the test process from any real user config, runtime sockets, sync port, or discovery.
    QTemporaryDir isolatedRoot;
    if (isolatedRoot.isValid()) {
        const QDir root(isolatedRoot.path());
        root.mkpath(QStringLiteral("home"));
        root.mkpath(QStringLiteral("xdg-config"));
        root.mkpath(QStringLiteral("xdg-data"));
        root.mkpath(QStringLiteral("runtime"));
        qputenv("HOME", root.filePath(QStringLiteral("home")).toUtf8());
        qputenv("XDG_CONFIG_HOME", root.filePath(QStringLiteral("xdg-config")).toUtf8());
        qputenv("XDG_DATA_HOME", root.filePath(QStringLiteral("xdg-data")).toUtf8());
        qputenv("ZINC_API_RUNTIME_DIR", root.filePath(QStringLiteral("runtime")).toUtf8());
    }

    qputenv("ZINC_SYNC_PORT", "0");
    qputenv("ZINC_SYNC_DISABLE_DISCOVERY", "1");

    qunsetenv("ZINC_DB_PATH");
    qunsetenv("ZINC_ATTACHMENTS_DIR");
    qunsetenv("ZINC_WORKSPACE_PATH");
    qunsetenv("ZINC_API_DISABLE");
    qunsetenv("STATE_DIRECTORY");

    QStandardPaths::setTestModeEnabled(true);

    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("zinc-daemon-tests"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("zinc.local"));
    QCoreApplication::setApplicationName(QStringLiteral("zinc_daemon_tests"));

    return Catch::Session().run(argc, argv);
}
