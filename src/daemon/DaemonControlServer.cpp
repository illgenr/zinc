#include "daemon/DaemonControlServer.hpp"

#include <QLocalServer>
#include <QLocalSocket>
#include <QTimer>

#include "ui/application/ApiClient.hpp"

namespace zinc::daemon {
namespace {

ControlResponse makeErrorResponse(const QString& code, const QString& message) {
    ControlResponse r;
    r.version = kControlProtocolVersion;
    r.ok = false;
    r.errorCode = code;
    r.errorMessage = message;
    return r;
}

} // namespace

DaemonControlServer::DaemonControlServer(Handler handler, QObject* parent)
    : QObject(parent)
    , handler_(std::move(handler))
    , server_(new QLocalServer(this))
{
    server_->setSocketOptions(QLocalServer::UserAccessOption);
    connect(server_, &QLocalServer::newConnection, this, &DaemonControlServer::onNewConnection);
}

DaemonControlServer::~DaemonControlServer() {
    close();
}

DaemonControlServer::ListenResult DaemonControlServer::listen(const QString& socketPath, QString* error) {
    if (server_->isListening()) {
        if (socketPath_ == socketPath) {
            if (error) error->clear();
            return ListenResult::Listening;
        }
        close();
    }

    if (zinc::ui::ownerAnswers(socketPath, 300)) {
        if (error) {
            *error = QStringLiteral("Another daemon already serves this control socket");
        }
        return ListenResult::AlreadyOwned;
    }

    QLocalServer::removeServer(socketPath);
    if (!server_->listen(socketPath)) {
        if (error) {
            *error = server_->errorString();
        }
        return ListenResult::Failed;
    }

    socketPath_ = socketPath;
    if (error) error->clear();
    return ListenResult::Listening;
}

bool DaemonControlServer::isListening() const {
    return server_->isListening();
}

void DaemonControlServer::onNewConnection() {
    while (auto* socket = server_->nextPendingConnection()) {
        if (static_cast<int>(connections_.size()) >= kMaxConnections) {
            sendResponse(socket, makeErrorResponse(QStringLiteral("limit-exceeded"),
                                                   QStringLiteral("Too many control connections")));
            socket->flush();
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            socket->disconnectFromServer();
            continue;
        }

        auto conn = std::make_shared<Connection>();
        conn->socket = socket;
        conn->readTimer = new QTimer(socket);
        conn->readTimer->setSingleShot(true);
        connect(conn->readTimer, &QTimer::timeout, this, [this, socket]() { drop(socket); });

        connections_.insert(socket, conn);
        connect(socket, &QLocalSocket::readyRead, this, [this, socket]() { onReadyRead(socket); });
        connect(socket, &QLocalSocket::disconnected, this, [this, socket]() { drop(socket); });
    }
}

void DaemonControlServer::onReadyRead(QLocalSocket* socket) {
    const auto it = connections_.find(socket);
    if (it == connections_.end()) {
        return;
    }
    const auto conn = it.value();
    const QByteArray data = socket->readAll();
    if (conn->closing) {
        return;
    }

    conn->decoder.append(data);
    for (;;) {
        const auto next = conn->decoder.next();
        if (next.state == application::frame::Decoder::Next::State::NeedMore) {
            break;
        }
        if (next.state == application::frame::Decoder::Next::State::Error) {
            using Kind = application::frame::DecodeError::Kind;
            const QString code = (next.error.kind == Kind::TooLarge)
                ? QStringLiteral("limit-exceeded")
                : QStringLiteral("invalid-request");
            conn->closing = true;
            sendResponse(socket, makeErrorResponse(code, application::frame::describe(next.error)));
            if (conn->socket) {
                socket->flush();
                socket->disconnectFromServer();
            }
            return;
        }
        onFrame(*conn, next.payload);
        if (conn->closing || !conn->socket) {
            return;
        }
    }

    if (conn->socket) {
        if (conn->decoder.atBoundary()) {
            conn->readTimer->stop();
        } else {
            conn->readTimer->start(kFrameReadTimeoutMs);
        }
    }
}

void DaemonControlServer::onFrame(Connection& c, const QByteArray& payload) {
    QString parseError;
    const auto request = parseControlRequest(payload, &parseError);
    if (!request) {
        sendResponse(c.socket, makeErrorResponse(QStringLiteral("invalid-request"), parseError));
        return;
    }

    ControlResponse response = handler_
        ? handler_(*request)
        : makeErrorResponse(QStringLiteral("internal-error"), QStringLiteral("Control handler is not installed"));
    sendResponse(c.socket, response);
}

void DaemonControlServer::sendResponse(QLocalSocket* socket, const ControlResponse& response) {
    if (!socket) {
        return;
    }
    auto bytes = serializeControlResponse(response, false);
    auto framed = application::frame::encode(bytes, kControlMaxFrameBytes);
    if (!framed) {
        bytes = serializeControlResponse(
            makeErrorResponse(QStringLiteral("limit-exceeded"),
                              QStringLiteral("Control response exceeds maximum frame size")),
            false);
        framed = application::frame::encode(bytes, kControlMaxFrameBytes);
    }
    if (!framed) {
        return;
    }
    socket->write(*framed);
    socket->flush();
    if (socket->bytesToWrite() > 2 * kControlMaxFrameBytes) {
        drop(socket);
    }
}

void DaemonControlServer::drop(QLocalSocket* socket) {
    const auto it = connections_.find(socket);
    if (it == connections_.end()) {
        return;
    }
    it.value()->socket = nullptr;
    connections_.erase(it);
    socket->disconnect(this);
    socket->abort();
    socket->deleteLater();
}

void DaemonControlServer::close() {
    const auto all = connections_.values();
    for (const auto& conn : all) {
        if (conn->socket) {
            conn->closing = true;
            conn->socket->flush();
            conn->socket->waitForBytesWritten(200);
        }
    }
    for (const auto& conn : all) {
        if (conn->socket) {
            drop(conn->socket);
        }
    }
    if (server_->isListening()) {
        server_->close();
    }
    if (!socketPath_.isEmpty()) {
        QLocalServer::removeServer(socketPath_);
        socketPath_.clear();
    }
}

} // namespace zinc::daemon
