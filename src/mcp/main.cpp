#include "mcp/LaunchConfig.hpp"
#include "mcp/McpServer.hpp"
#include "mcp/SignalWatcher.hpp"
#include "mcp/StdioTransport.hpp"
#include "mcp/ZincBackend.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QStringList>

#include <cstdio>

#if defined(Q_OS_WIN)
#include <fcntl.h>
#include <io.h>
#endif

#ifndef ZINC_APP_VERSION
#define ZINC_APP_VERSION "0.0.0"
#endif

namespace {

void stderrMessageHandler(QtMsgType, const QMessageLogContext&, const QString& msg) {
    const QByteArray utf8 = msg.toUtf8();
    std::fwrite(utf8.constData(), 1, static_cast<size_t>(utf8.size()), stderr);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

void writeStderrLine(const QString& text) {
    const QByteArray utf8 = text.toUtf8();
    std::fwrite(utf8.constData(), 1, static_cast<size_t>(utf8.size()), stderr);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

} // namespace

int main(int argc, char* argv[]) {
#if defined(Q_OS_WIN)
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    qInstallMessageHandler(stderrMessageHandler);

    QStringList rawArgs;
    for (int i = 1; i < argc; ++i) {
        rawArgs << QString::fromLocal8Bit(argv[i]);
    }

    const auto parsed = zinc::mcp::parseLaunchArguments(rawArgs);
    if (!parsed.options.has_value()) {
        writeStderrLine(parsed.error);
        return 2;
    }
    if (parsed.options->showHelp) {
        const QByteArray text = zinc::mcp::usageText().toUtf8();
        std::fwrite(text.constData(), 1, static_cast<size_t>(text.size()), stdout);
        std::fflush(stdout);
        return 0;
    }
    if (parsed.options->showVersion) {
        std::printf("zinc-mcp %s\n", ZINC_APP_VERSION);
        std::fflush(stdout);
        return 0;
    }

    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("zinc-mcp"));
    QCoreApplication::setApplicationVersion(QStringLiteral(ZINC_APP_VERSION));

    const auto resolved = zinc::mcp::resolveLaunchConfig(
        *parsed.options,
        QCoreApplication::applicationFilePath(),
        QDir::currentPath());
    if (!resolved.config.has_value()) {
        writeStderrLine(resolved.error);
        return 2;
    }

    zinc::mcp::SignalWatcher signalsWatcher;
    signalsWatcher.install();

    zinc::mcp::ZincBackend backend(*resolved.config);
    zinc::mcp::StdioTransport transport;

    zinc::mcp::McpServerOptions serverOpts;
    serverOpts.initialWorkspace = resolved.config->workspaceToken;
    serverOpts.serverVersion = QStringLiteral(ZINC_APP_VERSION);
    serverOpts.readOnly = resolved.config->readOnly;

    zinc::mcp::McpServer server(
        backend,
        std::move(serverOpts),
        [&transport](const QByteArray& bytes) { return transport.writeLine(bytes); });

    QObject::connect(&transport, &zinc::mcp::StdioTransport::lineReceived,
                     &server, &zinc::mcp::McpServer::handleLine);
    QObject::connect(&transport, &zinc::mcp::StdioTransport::oversizedLineReceived,
                     &server, &zinc::mcp::McpServer::handleOversizedLine);
    QObject::connect(&transport, &zinc::mcp::StdioTransport::eofReceived,
                     &server, &zinc::mcp::McpServer::handleInputClosed);
    QObject::connect(&signalsWatcher, &zinc::mcp::SignalWatcher::signalReceived,
                     &server, &zinc::mcp::McpServer::handleInputClosed);
    QObject::connect(&server, &zinc::mcp::McpServer::finished, &app, [&] {
        transport.stop();
        app.quit();
    });

    transport.start();
    const int rc = app.exec();
    transport.stop();
    return rc;
}
