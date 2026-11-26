#include "ui/SingleInstance.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>

namespace zinc::ui::single_instance {
namespace {
const QByteArray kAck = QByteArrayLiteral("ok\n");
}

QString serverName(const QString& scope) {
    const auto hash = QCryptographicHash::hash(scope.toUtf8(), QCryptographicHash::Sha256).toHex().left(24);
    return QStringLiteral("zinc-") + QString::fromLatin1(hash);
}

QString currentScope() {
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QLatin1Char('|')
        + QCoreApplication::applicationName() + QLatin1Char('|') + qEnvironmentVariable("USER", qEnvironmentVariable("USERNAME"));
}

bool forwardMessage(const QString& name, const QByteArray& message, int timeoutMs) {
    QLocalSocket socket;
    socket.connectToServer(name);
    if (!socket.waitForConnected(timeoutMs)) return false;
    socket.write(message + '\n');
    if (!socket.waitForBytesWritten(timeoutMs)) return false;
    while (socket.bytesAvailable() < kAck.size()) {
        if (!socket.waitForReadyRead(timeoutMs)) return false;
    }
    return socket.readLine() == kAck;
}

Server::Server(QObject* parent) : QObject(parent), server_(new QLocalServer(this)) {
    server_->setSocketOptions(QLocalServer::UserAccessOption);
    connect(server_, &QLocalServer::newConnection, this, [this] {
        while (auto* socket = server_->nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QLocalSocket::readyRead, this, [this, socket] {
                while (socket->canReadLine()) {
                    const auto message = socket->readLine().trimmed();
                    socket->write(kAck);
                    socket->flush();
                    emit messageReceived(message);
                }
            });
        }
    });
}

Server::~Server() = default;

bool Server::listen(const QString& name) {
    if (server_->listen(name)) return true;
    // Only reached after forwardMessage failed, so a socket in the way belongs to a dead instance.
    QLocalServer::removeServer(name);
    return server_->listen(name);
}

} // namespace zinc::ui::single_instance
