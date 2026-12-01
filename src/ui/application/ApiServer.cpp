#include "ui/application/ApiServer.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QTimer>

#include "application/Envelope.hpp"

namespace zinc::ui {

namespace {

using application::ApiError;
using application::ErrorCode;
using application::ResponseEnvelope;

ResponseEnvelope failure(const QJsonValue& id, ApiError error) {
    ResponseEnvelope r;
    r.id = id;
    r.ok = false;
    r.error = std::move(error);
    return r;
}

ApiError unavailable(const QString& reason, const QString& message) {
    return application::makeError(ErrorCode::WorkspaceUnavailable, message,
                                  QJsonObject{{QStringLiteral("reason"), reason}});
}

ApiError limitError(const QString& name, qint64 max, qint64 actual, const QString& message) {
    return application::makeError(ErrorCode::LimitExceeded, message,
                                  QJsonObject{{QStringLiteral("limit"), name}, {QStringLiteral("max"), max}, {QStringLiteral("actual"), actual}});
}

// {"cancel":"<id>"} and nothing else.
std::optional<QString> cancelTarget(const QByteArray& payload) {
    const auto doc = QJsonDocument::fromJson(payload);
    if (!doc.isObject()) return std::nullopt;
    const auto obj = doc.object();
    if (obj.size() != 1 || !obj.value(QStringLiteral("cancel")).isString()) return std::nullopt;
    return obj.value(QStringLiteral("cancel")).toString();
}

} // namespace

ApiServer::ApiServer(ApiServerHooks hooks, ApiServerOptions options, QObject* parent)
    : QObject(parent), hooks_(std::move(hooks)), options_(options), server_(new QLocalServer(this)) {
    clock_.start();
    // The socket file is owner-only (mode 0700 on Unix, a user-only ACL on Windows); the directory
    // holding it is private as well (application::endpoint::preparePrivateDirectory).
    server_->setSocketOptions(QLocalServer::UserAccessOption);
    connect(server_, &QLocalServer::newConnection, this, &ApiServer::onNewConnection);
}

ApiServer::~ApiServer() { close(); }

ApiServer::ListenResult ApiServer::listen(const QString& socketName, QString* error) {
    {
        QLocalSocket probe;
        probe.connectToServer(socketName);
        if (probe.waitForConnected(300)) {
            probe.abort();
            if (error) *error = QStringLiteral("Another process already serves this storage instance"); // i18n-ignore: API protocol text stays English
            return ListenResult::AlreadyOwned;
        }
    }
    QLocalServer::removeServer(socketName);  // a socket file nobody answers on belongs to a dead process
    if (!server_->listen(socketName)) {
        if (error) *error = server_->errorString();
        return ListenResult::Failed;
    }
    return ListenResult::Listening;
}

bool ApiServer::isListening() const { return server_->isListening(); }

int ApiServer::queuedCount() const {
    int n = 0;
    for (const auto& c : connections_) n += static_cast<int>(c->queue.size());
    return n;
}

void ApiServer::setPaused(bool paused) {
    paused_ = paused;
    if (paused_) return;
    for (const auto& c : connections_) schedule(*c);
}

void ApiServer::onNewConnection() {
    while (auto* socket = server_->nextPendingConnection()) {
        if (static_cast<int>(connections_.size()) >= options_.maxConnections) {
            const auto bytes = application::serializeResponse(failure(
                QJsonValue::Null, limitError(QStringLiteral("maxConnections"), options_.maxConnections, options_.maxConnections + 1,
                                             QStringLiteral("Too many connections to this Zinc instance")))); // i18n-ignore: API protocol text stays English
            if (const auto framed = application::frame::encode(bytes)) socket->write(*framed);
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            socket->disconnectFromServer();
            continue;
        }
        auto c = std::make_shared<Connection>();
        c->socket = socket;
        c->decoder = application::frame::Decoder(options_.maxFrameBytes);
        c->readTimer = new QTimer(socket);
        c->readTimer->setSingleShot(true);
        connect(c->readTimer, &QTimer::timeout, this, [this, socket] { drop(socket); });
        connections_.insert(socket, c);
        connect(socket, &QLocalSocket::readyRead, this, [this, socket] { onReadyRead(socket); });
        connect(socket, &QLocalSocket::disconnected, this, [this, socket] { drop(socket); });
    }
}

void ApiServer::drop(QLocalSocket* socket) {
    const auto it = connections_.find(socket);
    if (it == connections_.end()) return;
    // Queued requests of a vanished client never run (cancelled before the commit point: no effect).
    // A request already past its commit point keeps its effect; the reply is simply undeliverable.
    it.value()->socket = nullptr;
    it.value()->queue.clear();
    connections_.erase(it);
    socket->disconnect(this);
    socket->abort();
    socket->deleteLater();
}

void ApiServer::onReadyRead(QLocalSocket* socket) {
    const auto it = connections_.find(socket);
    if (it == connections_.end()) return;
    const auto c = it.value();
    const auto data = socket->readAll();
    if (c->closing) return;
    c->decoder.append(data);
    for (;;) {
        auto next = c->decoder.next();
        if (next.state == application::frame::Decoder::Next::State::NeedMore) break;
        if (next.state == application::frame::Decoder::Next::State::Error) {
            using Kind = application::frame::DecodeError::Kind;
            const auto& e = next.error;
            ApiError error;
            if (e.kind == Kind::TooLarge) {
                error = limitError(QStringLiteral("maxFrameBytes"), options_.maxFrameBytes, e.declared,
                                   QStringLiteral("The frame is larger than the frame limit")); // i18n-ignore: API protocol text stays English
            } else if (e.kind == Kind::UnsupportedVersion) {
                error = application::makeError(ErrorCode::UnsupportedVersion, application::frame::describe(e),
                                               QJsonObject{{QStringLiteral("supportedWire"), QJsonArray{application::frame::kWireVersion}}});
            } else {
                error = application::makeError(ErrorCode::InvalidRequest, application::frame::describe(e));
            }
            rejectAndClose(*c, std::move(error));
            return;
        }
        onFrame(*c, next.payload);
        if (c->closing || !c->socket) return;
    }
    if (c->socket) {
        if (c->decoder.atBoundary()) c->readTimer->stop();
        else c->readTimer->start(options_.frameReadTimeoutMs);
    }
}

void ApiServer::onFrame(Connection& c, const QByteArray& payload) {
    if (const auto target = cancelTarget(payload)) {
        for (auto it = c.queue.begin(); it != c.queue.end(); ++it) {
            if (it->request.id != *target) continue;
            const auto id = it->request.id;
            c.queue.erase(it);
            (void)c.ledger.begin(id);
            c.ledger.finish(id);
            reply(c, failure(id, application::makeError(ErrorCode::Cancelled, QStringLiteral("The request was cancelled before it started; it had no effect")))); // i18n-ignore: API protocol text stays English
            return;
        }
        return;  // not queued: finished or running, cancellation never undoes a commit
    }
    const auto parsed = application::parseRequest(payload);
    if (!parsed.request) {
        reply(c, failure(parsed.id, parsed.error));
        return;
    }
    const auto& request = *parsed.request;
    for (const auto& pending : c.queue) {
        if (pending.request.id == request.id) {
            reply(c, failure(request.id, application::makeError(ErrorCode::DuplicateRequest, QStringLiteral("Request id is already in use on this connection"), // i18n-ignore: API protocol text stays English
                                                                 QJsonObject{{QStringLiteral("state"), QStringLiteral("in-flight")}})));
            return;
        }
    }
    if (static_cast<int>(c.queue.size()) >= options_.maxInFlight) {
        reply(c, failure(request.id, limitError(QStringLiteral("maxInFlightPerConnection"), options_.maxInFlight, options_.maxInFlight + 1,
                                                QStringLiteral("Too many unfinished requests on this connection")))); // i18n-ignore: API protocol text stays English
        return;
    }
    c.queue.push_back(Pending{request, hooks_.workspaceToken ? hooks_.workspaceToken() : QString(), clock_.elapsed()});
    schedule(c);
}

void ApiServer::schedule(Connection& c) {
    if (c.scheduled || c.queue.empty() || paused_ || !c.socket) return;
    c.scheduled = true;
    const QPointer<QLocalSocket> socket = c.socket;
    QTimer::singleShot(0, this, [this, socket] {
        if (socket) processOne(socket);
    });
}

void ApiServer::processOne(QLocalSocket* socket) {
    const auto it = connections_.find(socket);
    if (it == connections_.end()) return;
    const auto c = it.value();
    c->scheduled = false;
    if (paused_ || c->queue.empty()) return;
    const auto pending = c->queue.front();
    c->queue.pop_front();

    ResponseEnvelope response;
    const auto token = hooks_.workspaceToken ? hooks_.workspaceToken() : QString();
    if (token != pending.workspaceToken) {
        (void)c->ledger.begin(pending.request.id);
        c->ledger.finish(pending.request.id);
        response = failure(pending.request.id,
                           unavailable(QStringLiteral("switched"), QStringLiteral("The workspace changed before the request ran; it had no effect"))); // i18n-ignore: API protocol text stays English
    } else if (clock_.elapsed() - pending.enqueuedMs > options_.requestTimeoutMs) {
        (void)c->ledger.begin(pending.request.id);
        c->ledger.finish(pending.request.id);
        response = failure(pending.request.id,
                           application::makeError(ErrorCode::Cancelled, QStringLiteral("The request waited longer than the request timeout; it had no effect"))); // i18n-ignore: API protocol text stays English
    } else {
        ++requestsRun_;
        response = dispatcher_.dispatch(pending.request, hooks_.context(), &c->ledger);
    }
    reply(*c, std::move(response));
    if (c->socket) schedule(*c);
}

void ApiServer::reply(Connection& c, ResponseEnvelope response) {
    if (!c.socket) return;
    auto bytes = application::serializeResponse(response);
    if (bytes.size() > options_.maxFrameBytes) {
        bytes = application::serializeResponse(failure(
            response.id, limitError(QStringLiteral("maxFrameBytes"), options_.maxFrameBytes, bytes.size(),
                                    QStringLiteral("The response is larger than the frame limit")))); // i18n-ignore: API protocol text stays English
    }
    const auto framed = application::frame::encode(bytes, options_.maxFrameBytes);
    if (!framed) return;
    c.socket->write(*framed);
    if (c.socket->bytesToWrite() > 2 * options_.maxFrameBytes) drop(c.socket);  // a reader that never reads
}

void ApiServer::rejectAndClose(Connection& c, ApiError error) {
    if (!c.socket) return;
    c.closing = true;
    reply(c, failure(QJsonValue::Null, std::move(error)));
    if (c.socket) c.socket->disconnectFromServer();
}

void ApiServer::answerQueued(Connection& c, const QString& reason, const QString& message) {
    while (!c.queue.empty()) {
        const auto id = c.queue.front().request.id;
        c.queue.pop_front();
        (void)c.ledger.begin(id);
        c.ledger.finish(id);
        reply(c, failure(id, unavailable(reason, message)));
    }
}

void ApiServer::revokeQueued(const QString& reason) {
    const auto all = connections_.values();
    for (const auto& c : all) {
        answerQueued(*c, reason, QStringLiteral("The workspace changed before the request ran; it had no effect")); // i18n-ignore: API protocol text stays English
    }
}

void ApiServer::close(const QString& reason) {
    const auto all = connections_.values();
    for (const auto& c : all) {
        answerQueued(*c, reason, QStringLiteral("Zinc is shutting down; the request had no effect")); // i18n-ignore: API protocol text stays English
        if (c->socket) {
            c->closing = true;
            c->socket->flush();
            c->socket->waitForBytesWritten(200);
        }
    }
    for (const auto& c : all) {
        if (c->socket) drop(c->socket);
    }
    server_->close();
}

} // namespace zinc::ui
