#include "daemon/DaemonControlClient.hpp"

#include <QElapsedTimer>
#include <QLocalSocket>

#include <algorithm>

#include "application/Frame.hpp"

namespace zinc::daemon {
namespace {

ControlCallOutcome makeUnavailable(const QString& reason, const QString& error) {
    ControlCallOutcome out;
    out.kind = ControlCallOutcome::Kind::Unavailable;
    out.reason = reason;
    out.error = error;
    return out;
}

} // namespace

ControlCallOutcome callControl(const QString& socketPath,
                               const ControlRequest& request,
                               int timeoutMs) {
    const int effectiveTimeoutMs = std::max(1, timeoutMs);
    QElapsedTimer clock;
    clock.start();
    const auto remaining = [&]() {
        return std::max<qint64>(1, effectiveTimeoutMs - clock.elapsed());
    };

    QLocalSocket socket;
    socket.connectToServer(socketPath);
    if (!socket.waitForConnected(static_cast<int>(std::min<qint64>(remaining(), 3000)))) {
        switch (socket.error()) {
        case QLocalSocket::ServerNotFoundError:
        case QLocalSocket::ConnectionRefusedError: {
            ControlCallOutcome out;
            out.kind = ControlCallOutcome::Kind::NoOwner;
            out.error = socket.errorString();
            return out;
        }
        case QLocalSocket::SocketAccessError:
            return makeUnavailable(QStringLiteral("access-denied"), socket.errorString());
        default:
            return makeUnavailable(QStringLiteral("connect-failed"), socket.errorString());
        }
    }

    const QByteArray payload = serializeControlRequest(request);
    const auto framed = application::frame::encode(payload, kControlMaxFrameBytes);
    if (!framed) {
        return makeUnavailable(QStringLiteral("too-large"),
                               QStringLiteral("Control request exceeds maximum frame size"));
    }

    socket.write(*framed);
    while (socket.bytesToWrite() > 0) {
        if (!socket.waitForBytesWritten(static_cast<int>(std::min<qint64>(remaining(), 1000)))
            && clock.elapsed() >= effectiveTimeoutMs) {
            return makeUnavailable(QStringLiteral("timeout"),
                                   QStringLiteral("Timed out writing control request"));
        }
        if (socket.state() != QLocalSocket::ConnectedState) {
            return makeUnavailable(QStringLiteral("disconnected"), socket.errorString());
        }
    }

    application::frame::Decoder decoder(kControlMaxFrameBytes);
    for (;;) {
        const auto next = decoder.next();
        if (next.state == application::frame::Decoder::Next::State::Error) {
            return makeUnavailable(QStringLiteral("protocol-mismatch"),
                                   application::frame::describe(next.error));
        }
        if (next.state == application::frame::Decoder::Next::State::Frame) {
            QString parseError;
            const auto parsed = parseControlResponse(next.payload, &parseError);
            if (!parsed) {
                return makeUnavailable(QStringLiteral("protocol-mismatch"), parseError);
            }
            ControlCallOutcome out;
            out.kind = ControlCallOutcome::Kind::Response;
            out.response = *parsed;
            return out;
        }

        if (clock.elapsed() >= effectiveTimeoutMs) {
            return makeUnavailable(QStringLiteral("timeout"),
                                   QStringLiteral("Timed out waiting for control response"));
        }
        if (!socket.waitForReadyRead(static_cast<int>(std::min<qint64>(remaining(), 1000)))) {
            if (socket.state() != QLocalSocket::ConnectedState && socket.bytesAvailable() == 0) {
                return makeUnavailable(QStringLiteral("disconnected"), socket.errorString());
            }
            continue;
        }
        decoder.append(socket.readAll());
    }
}

} // namespace zinc::daemon
