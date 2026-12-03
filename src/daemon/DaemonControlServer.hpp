#pragma once

#include <QHash>
#include <QObject>
#include <QString>

#include <functional>
#include <memory>

#include "application/Frame.hpp"
#include "daemon/DaemonControlProtocol.hpp"

class QLocalServer;
class QLocalSocket;
class QTimer;

namespace zinc::daemon {

/**
 * DaemonControlServer - Local IPC server for administrative `zincctl` control commands.
 */
class DaemonControlServer : public QObject {
    Q_OBJECT

public:
    using Handler = std::function<ControlResponse(const ControlRequest&)>;

    static constexpr int kMaxConnections = 8;
    static constexpr int kFrameReadTimeoutMs = 10000;

    enum class ListenResult { Listening, AlreadyOwned, Failed };

    explicit DaemonControlServer(Handler handler, QObject* parent = nullptr);
    ~DaemonControlServer() override;

    [[nodiscard]] ListenResult listen(const QString& socketPath, QString* error = nullptr);
    [[nodiscard]] bool isListening() const;
    [[nodiscard]] int connectionCount() const { return static_cast<int>(connections_.size()); }
    void close();

private:
    struct Connection {
        QLocalSocket* socket = nullptr;
        application::frame::Decoder decoder{kControlMaxFrameBytes};
        QTimer* readTimer = nullptr;
        bool closing = false;
    };

    void onNewConnection();
    void onReadyRead(QLocalSocket* socket);
    void onFrame(Connection& c, const QByteArray& payload);
    void sendResponse(QLocalSocket* socket, const ControlResponse& response);
    void drop(QLocalSocket* socket);

    Handler handler_;
    QLocalServer* server_ = nullptr;
    QHash<QLocalSocket*, std::shared_ptr<Connection>> connections_;
    QString socketPath_;
};

} // namespace zinc::daemon
