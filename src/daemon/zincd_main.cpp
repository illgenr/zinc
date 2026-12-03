#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QTextStream>
#include <QUrl>

#include "daemon/DaemonApplication.hpp"
#include "daemon/DaemonConfig.hpp"
#include "daemon/SignalWatcher.hpp"
#include "ui/DataStore.hpp"
#include "ui/WorkspaceDirectory.hpp"
#include "ui/process_signals.hpp"

#ifndef ZINC_APP_VERSION
#define ZINC_APP_VERSION "0.0.0"
#endif

namespace {

void applyLogLevelFilter(const QString& level) {
    if (level == QLatin1String("debug")) {
        QLoggingCategory::setFilterRules(QStringLiteral("*.debug=true\nqt.*.debug=false"));
    } else if (level == QLatin1String("info")) {
        QLoggingCategory::setFilterRules(QStringLiteral("*.debug=false"));
    } else if (level == QLatin1String("warning")) {
        QLoggingCategory::setFilterRules(QStringLiteral("*.debug=false\n*.info=false"));
    } else if (level == QLatin1String("error")) {
        QLoggingCategory::setFilterRules(QStringLiteral("*.debug=false\n*.info=false\n*.warning=false"));
    }
}

int initializeWorkspace(const QString& initPath, QTextStream& out, QTextStream& err) {
    if (!QFileInfo::exists(initPath) && !QDir().mkpath(initPath)) {
        err << QStringLiteral("Failed to create workspace directory: %1").arg(initPath) << Qt::endl;
        return zinc::daemon::kExitStartupError;
    }

    {
        QString wsErr;
        auto ws = zinc::ui::WorkspaceDirectory::open(
            initPath, wsErr, false, zinc::ui::WorkspaceDirectory::OpenMode::CreateOrOpen);
        if (!ws) {
            err << (wsErr.isEmpty()
                        ? QStringLiteral("Failed to initialize workspace directory: %1").arg(initPath)
                        : wsErr)
                << Qt::endl;
            return zinc::daemon::kExitStartupError;
        }
    }

    zinc::ui::DataStore store;
    QString storeErr;
    QObject::connect(&store, &zinc::ui::DataStore::error, &store, [&storeErr](const QString& msg) {
        if (storeErr.isEmpty()) {
            storeErr = msg;
        }
    });

    if (!store.openWorkspaceDirectory(QUrl::fromLocalFile(initPath)) || !store.isReady()) {
        err << (storeErr.isEmpty()
                    ? QStringLiteral("Failed to initialize workspace database: %1").arg(initPath)
                    : storeErr)
            << Qt::endl;
        return zinc::daemon::kExitStartupError;
    }

    out << initPath << Qt::endl;
    return zinc::daemon::kExitOk;
}

} // namespace

int main(int argc, char* argv[]) {
    zinc::ui::install_process_signal_handlers();

    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("Zinc"));
    QCoreApplication::setApplicationVersion(QStringLiteral(ZINC_APP_VERSION));
    QCoreApplication::setOrganizationName(QStringLiteral("Zinc"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("zinc.local"));

    QTextStream out(stdout);
    QTextStream err(stderr);

    const auto parsed = zinc::daemon::parseDaemonConfig(app.arguments().mid(1));
    if (parsed.config.showHelp) {
        out << zinc::daemon::daemonUsageText();
        out.flush();
        return zinc::daemon::kExitOk;
    }
    if (parsed.config.showVersion) {
        out << QStringLiteral("zincd %1").arg(QStringLiteral(ZINC_APP_VERSION)) << Qt::endl;
        return zinc::daemon::kExitOk;
    }
    if (!parsed.ok) {
        err << parsed.error << Qt::endl;
        return parsed.exitCode;
    }

    if (!parsed.config.initWorkspacePath.isEmpty()) {
        return initializeWorkspace(parsed.config.initWorkspacePath, out, err);
    }

    applyLogLevelFilter(parsed.config.logLevel);

    zinc::daemon::SignalWatcher signalWatcher;
    if (!signalWatcher.isInstalled()) {
        QString sigErr;
        if (!signalWatcher.install(&sigErr)) {
            err << (sigErr.isEmpty() ? QStringLiteral("Failed to install signal handlers") : sigErr) << Qt::endl;
            return zinc::daemon::kExitStartupError;
        }
    }

    zinc::daemon::DaemonApplication daemon(parsed.config);
    QObject::connect(&signalWatcher, &zinc::daemon::SignalWatcher::signalReceived, &daemon,
                     [&daemon](int sig) {
                         daemon.requestShutdown(QStringLiteral("signal-%1").arg(sig), zinc::daemon::kExitOk);
                     });

    QString startError;
    int startExitCode = zinc::daemon::kExitStartupError;
    if (!daemon.start(&startError, &startExitCode)) {
        err << startError << Qt::endl;
        return startExitCode;
    }

    const int loopCode = app.exec();
    return daemon.exitCode() != zinc::daemon::kExitOk ? daemon.exitCode() : loopCode;
}
