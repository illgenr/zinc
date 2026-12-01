#include "ui/application/ApiClient.hpp"

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>

#include "application/Frame.hpp"
#include "application/Limits.hpp"

namespace zinc::ui {

namespace {

ClientOutcome unavailable(const QString& reason, const QString& detail, bool sent) {
    ClientOutcome out;
    out.kind = ClientOutcome::Kind::Unavailable;
    out.reason = reason;
    out.detail = detail;
    out.requestSent = sent;
    return out;
}

} // namespace

int defaultClientTimeoutMs() {
    bool ok = false;
    const int fromEnv = qEnvironmentVariable("ZINC_API_CLIENT_TIMEOUT_MS").toInt(&ok);
    if (ok && fromEnv > 0) return fromEnv;
    return application::limits::kRequestTimeoutMs + 5000;
}

bool ownerAnswers(const QString& socketName, int timeoutMs) {
    QLocalSocket socket;
    socket.connectToServer(socketName);
    const bool connected = socket.waitForConnected(timeoutMs);
    socket.abort();
    return connected;
}

ClientOutcome callOwner(const QString& socketName, const QByteArray& requestJson, int timeoutMs) {
    QElapsedTimer clock;
    clock.start();
    const auto remaining = [&] { return std::max<qint64>(1, timeoutMs - clock.elapsed()); };

    QLocalSocket socket;
    socket.connectToServer(socketName);
    if (!socket.waitForConnected(static_cast<int>(std::min<qint64>(remaining(), 3000)))) {
        switch (socket.error()) {
        case QLocalSocket::ServerNotFoundError:
        case QLocalSocket::ConnectionRefusedError:
            return {};  // NoOwner
        case QLocalSocket::SocketAccessError:
            return unavailable(QStringLiteral("access-denied"), socket.errorString(), false);
        default:
            return unavailable(QStringLiteral("connect-failed"), socket.errorString(), false);
        }
    }

    const auto framed = application::frame::encode(requestJson);
    if (!framed) {
        ClientOutcome out;
        out.kind = ClientOutcome::Kind::Response;
        application::ResponseEnvelope r;
        r.ok = false;
        r.error = application::makeError(application::ErrorCode::LimitExceeded, QStringLiteral("Request is larger than the frame limit"), // i18n-ignore: API protocol text stays English
                                         QJsonObject{{QStringLiteral("limit"), QStringLiteral("maxFrameBytes")},
                                                     {QStringLiteral("max"), application::limits::kMaxFrameBytes},
                                                     {QStringLiteral("actual"), static_cast<qint64>(requestJson.size())}});
        out.response = r;
        return out;
    }
    socket.write(*framed);
    while (socket.bytesToWrite() > 0) {
        if (!socket.waitForBytesWritten(static_cast<int>(std::min<qint64>(remaining(), 1000))) && clock.elapsed() >= timeoutMs) {
            return unavailable(QStringLiteral("timeout"), QStringLiteral("writing the request"), true);
        }
        if (socket.state() != QLocalSocket::ConnectedState) return unavailable(QStringLiteral("disconnected"), socket.errorString(), true);
    }

    application::frame::Decoder decoder;
    const QString expectedId = [&] {
        const auto doc = QJsonDocument::fromJson(requestJson);
        return doc.object().value(QStringLiteral("id")).toString();
    }();
    for (;;) {
        auto next = decoder.next();
        if (next.state == application::frame::Decoder::Next::State::Error) {
            return unavailable(QStringLiteral("protocol-mismatch"), application::frame::describe(next.error), true);
        }
        if (next.state == application::frame::Decoder::Next::State::Frame) {
            const auto response = application::parseResponse(next.payload);
            if (!response) return unavailable(QStringLiteral("protocol-mismatch"), QStringLiteral("undecodable reply"), true);
            // Connection-level errors (bad frame, too many connections) carry a null id.
            if (!response->id.isNull() && response->id.toString() != expectedId) {
                return unavailable(QStringLiteral("protocol-mismatch"), QStringLiteral("reply for another request"), true);
            }
            ClientOutcome out;
            out.kind = ClientOutcome::Kind::Response;
            out.response = *response;
            return out;
        }
        if (clock.elapsed() >= timeoutMs) return unavailable(QStringLiteral("timeout"), QStringLiteral("waiting for the reply"), true);
        if (!socket.waitForReadyRead(static_cast<int>(std::min<qint64>(remaining(), 1000)))) {
            if (socket.state() != QLocalSocket::ConnectedState && socket.bytesAvailable() == 0) {
                return unavailable(QStringLiteral("disconnected"), socket.errorString(), true);
            }
            continue;
        }
        decoder.append(socket.readAll());
    }
}

} // namespace zinc::ui
