#include "network/transport.hpp"
#include <QDebug>
#include <limits>

namespace zinc::network {

namespace {
bool sync_debug_enabled() {
    return qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC");
}

void configure_low_latency_socket(QTcpSocket* socket) {
    if (!socket) {
        return;
    }
    // Reduce tiny-frame latency (presence/patches) and keep idle links warm.
    socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    socket->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
}

QString bytes_to_hex(const std::vector<uint8_t>& bytes) {
    QByteArray raw;
    raw.resize(static_cast<int>(bytes.size()));
    for (int i = 0; i < raw.size(); ++i) {
        raw[i] = static_cast<char>(bytes[static_cast<size_t>(i)]);
    }
    return QString::fromLatin1(raw.toHex());
}

QString endpoint_label(const QHostAddress& host, const QString& hostName, uint16_t port) {
    const auto resolvedHost = !hostName.isEmpty()
        ? hostName
        : (host.isNull() ? QStringLiteral("<unknown>") : host.toString());
    return QStringLiteral("%1:%2").arg(resolvedHost).arg(port);
}

QString state_name(Connection::State state) {
    switch (state) {
        case Connection::State::Disconnected: return QStringLiteral("Disconnected");
        case Connection::State::Connecting: return QStringLiteral("Connecting");
        case Connection::State::Handshaking: return QStringLiteral("Handshaking");
        case Connection::State::Connected: return QStringLiteral("Connected");
        case Connection::State::Failed: return QStringLiteral("Failed");
    }
    return QStringLiteral("Unknown");
}

QString type_name(MessageType type) {
    switch (type) {
        case MessageType::NoiseMessage1: return QStringLiteral("NoiseMessage1");
        case MessageType::NoiseMessage2: return QStringLiteral("NoiseMessage2");
        case MessageType::NoiseMessage3: return QStringLiteral("NoiseMessage3");
        case MessageType::Hello: return QStringLiteral("Hello");
        case MessageType::PairingComplete: return QStringLiteral("PairingComplete");
        case MessageType::PairingReject: return QStringLiteral("PairingReject");
        case MessageType::Ping: return QStringLiteral("Ping");
        case MessageType::Pong: return QStringLiteral("Pong");
        case MessageType::Unpair: return QStringLiteral("Unpair");
        case MessageType::Disconnect: return QStringLiteral("Disconnect");
        case MessageType::PagesSnapshot: return QStringLiteral("PagesSnapshot");
        case MessageType::PresenceUpdate: return QStringLiteral("PresenceUpdate");
    }
    return QStringLiteral("Unknown");
}
} // namespace

// ============================================================================
// Connection
// ============================================================================

Connection::Connection(QObject* parent)
    : QObject(parent)
    , socket_(std::make_unique<QTcpSocket>(this))
{
    configure_low_latency_socket(socket_.get());
    connect(socket_.get(), &QTcpSocket::connected, 
            this, &Connection::onSocketConnected);
    connect(socket_.get(), &QTcpSocket::disconnected, 
            this, &Connection::onSocketDisconnected);
    connect(socket_.get(), &QTcpSocket::errorOccurred,
            this, &Connection::onSocketError);
    connect(socket_.get(), &QTcpSocket::readyRead, 
            this, &Connection::onReadyRead);
}

Connection::~Connection() {
    disconnect();
}

QHostAddress Connection::peerAddress() const {
    return socket_ ? socket_->peerAddress() : QHostAddress{};
}

uint16_t Connection::peerPort() const {
    return socket_ ? static_cast<uint16_t>(socket_->peerPort()) : 0;
}

void Connection::connectToPeer(const QHostAddress& host, uint16_t port,
                               const crypto::KeyPair& local_keys) {
    local_keys_ = local_keys;
    noise_role_ = crypto::NoiseRole::Initiator;
    read_buffer_.clear();
    noise_ = std::make_unique<crypto::NoiseSession>(
        crypto::NoiseRole::Initiator, local_keys_);
    connect_host_ = host;
    connect_host_name_ = host.toString();
    connect_port_ = port;
    configure_low_latency_socket(socket_.get());
    
    setState(State::Connecting);
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: socket connectToHost(hostaddress)"
                << "endpoint=" << endpoint_label(host, connect_host_name_, port)
                << "local_has_static_key=" << true;
    }
    socket_->connectToHost(host, port);
}

void Connection::connectToPeer(const QString& host, uint16_t port,
                               const crypto::KeyPair& local_keys) {
    local_keys_ = local_keys;
    noise_role_ = crypto::NoiseRole::Initiator;
    read_buffer_.clear();
    noise_ = std::make_unique<crypto::NoiseSession>(
        crypto::NoiseRole::Initiator, local_keys_);
    connect_host_ = QHostAddress{};
    connect_host_name_ = host.trimmed();
    connect_port_ = port;
    configure_low_latency_socket(socket_.get());

    setState(State::Connecting);
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: socket connectToHost(hostname)"
                << "endpoint=" << endpoint_label(connect_host_, connect_host_name_, port)
                << "local_has_static_key=" << true;
    }
    socket_->connectToHost(connect_host_name_, port);
}

void Connection::acceptConnection(QTcpSocket* socket,
                                  const crypto::KeyPair& local_keys) {
    local_keys_ = local_keys;
    noise_role_ = crypto::NoiseRole::Responder;
    read_buffer_.clear();
    noise_ = std::make_unique<crypto::NoiseSession>(
        crypto::NoiseRole::Responder, local_keys_);
    
    // Take ownership of socket
    socket->setParent(this);
    socket_.reset(socket);
    configure_low_latency_socket(socket_.get());
    
    connect(socket_.get(), &QTcpSocket::disconnected, 
            this, &Connection::onSocketDisconnected);
    connect(socket_.get(), &QTcpSocket::errorOccurred,
            this, &Connection::onSocketError);
    connect(socket_.get(), &QTcpSocket::readyRead, 
            this, &Connection::onReadyRead);

    connect_host_ = socket_ ? socket_->peerAddress() : QHostAddress{};
    connect_host_name_ = connect_host_.toString();
    connect_port_ = socket_ ? static_cast<uint16_t>(socket_->peerPort()) : 0;
    
    setState(State::Handshaking);
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: socket accepted"
                << "peer_endpoint=" << endpoint_label(connect_host_, connect_host_name_, connect_port_)
                << "local_endpoint=" << endpoint_label(socket_ ? socket_->localAddress() : QHostAddress{},
                                                      socket_ ? socket_->localAddress().toString() : QString{},
                                                      socket_ ? static_cast<uint16_t>(socket_->localPort()) : 0)
                << "role=Responder";
    }
    // Wait for initiator's message 1
}

void Connection::disconnect() {
    if (state_ != State::Disconnected) {
        if (sync_debug_enabled()) {
            qInfo() << "SYNC: socket disconnect state=" << state_name(state_);
        }
        // Avoid growing the socket write buffer during teardown. A best-effort Disconnect
        // frame is useful when the channel is otherwise idle, but not while large snapshot
        // frames are still queued.
        if (state_ == State::Connected &&
            socket_ &&
            socket_->state() == QAbstractSocket::ConnectedState &&
            socket_->bytesToWrite() == 0) {
            send(MessageType::Disconnect, {});
        }
        
        socket_->disconnectFromHost();
        connect_host_ = QHostAddress{};
        connect_host_name_.clear();
        connect_port_ = 0;
        setState(State::Disconnected);
    }
}

Result<void, Error> Connection::send(MessageType type, 
                                     const std::vector<uint8_t>& payload) {
    if (state_ == State::Connected && noise_ && noise_->is_transport_ready()) {
        // Encrypt the payload
        auto encrypted = noise_->encrypt(payload);
        if (encrypted.is_err()) {
            return Result<void, Error>::err(encrypted.unwrap_err());
        }
        return sendRaw(type, encrypted.unwrap());
    } else if (state_ == State::Handshaking) {
        // During handshake, send unencrypted
        return sendRaw(type, payload);
    }
    
    return Result<void, Error>::err(Error{"Not connected"});
}

const crypto::PublicKey& Connection::remotePeerKey() const {
    static crypto::PublicKey empty{};
    if (noise_) {
        return noise_->remote_static_key();
    }
    return empty;
}

void Connection::setState(State state) {
    if (state_ != state) {
        if (sync_debug_enabled()) {
            qInfo() << "SYNC: socket state" << state_name(state_) << "->" << state_name(state);
        }
        state_ = state;
        emit stateChanged(state);
    }
}

void Connection::onSocketConnected() {
    configure_low_latency_socket(socket_.get());
    setState(State::Handshaking);
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: socket connected, starting handshake"
                << "peer_endpoint=" << endpoint_label(socket_ ? socket_->peerAddress() : QHostAddress{},
                                                     connect_host_name_,
                                                     connect_port_ != 0 ? connect_port_ : static_cast<uint16_t>(socket_ ? socket_->peerPort() : 0))
                << "local_endpoint=" << endpoint_label(socket_ ? socket_->localAddress() : QHostAddress{},
                                                      socket_ ? socket_->localAddress().toString() : QString{},
                                                      socket_ ? static_cast<uint16_t>(socket_->localPort()) : 0)
                << "role=Initiator";
    }
    
    // Initiator sends message 1
    auto msg1_result = noise_->create_message1();
    if (msg1_result.is_err()) {
        qWarning() << "SYNC: handshake create message1 failed"
                   << QString::fromStdString(msg1_result.unwrap_err().message);
        emit error(QString::fromStdString(msg1_result.unwrap_err().message));
        setState(State::Failed);
        return;
    }
    
    auto msg1_bytes = crypto::serialize_message1(msg1_result.unwrap());
    sendRaw(MessageType::NoiseMessage1, msg1_bytes);
}

void Connection::onSocketDisconnected() {
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: socket disconnected"
                << "state=" << state_name(state_)
                << "peer_endpoint=" << endpoint_label(connect_host_, connect_host_name_, connect_port_);
    }
    connect_host_ = QHostAddress{};
    connect_host_name_.clear();
    connect_port_ = 0;
    read_buffer_.clear();
    setState(State::Disconnected);
    emit disconnected();
}

void Connection::onSocketError(QAbstractSocket::SocketError err) {
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: socket error" << static_cast<int>(err) << socket_->errorString()
                << "state=" << state_name(state_);
    }
    const auto hostName = !connect_host_name_.isEmpty()
        ? connect_host_name_
        : (connect_host_.isNull() ? socket_->peerAddress().toString() : connect_host_.toString());
    const auto port = connect_port_ != 0 ? connect_port_ : static_cast<uint16_t>(socket_->peerPort());
    const auto where = (hostName.isEmpty() || port == 0)
        ? QStringLiteral("")
        : QStringLiteral(" (%1:%2)").arg(hostName).arg(port);
    emit error(socket_->errorString() + where);
    if (state_ == State::Connecting || state_ == State::Handshaking) {
        setState(State::Failed);
    }
}

void Connection::onReadyRead() {
    const auto incoming = socket_->readAll();
    read_buffer_.append(incoming);
    if (sync_debug_enabled()) {
        qInfo() << "SYNC: socket readyRead"
                << "bytes=" << incoming.size()
                << "buffered=" << read_buffer_.size()
                << "state=" << state_name(state_)
                << "peer_endpoint=" << endpoint_label(connect_host_, connect_host_name_,
                                                      connect_port_ != 0 ? connect_port_ : static_cast<uint16_t>(socket_ ? socket_->peerPort() : 0));
    }

    // Defensive: reject unreasonably large messages to avoid allocation spikes or integer overflows.
    static constexpr size_t kMaxMessagePayloadBytes = 10 * 1024 * 1024; // 10 MiB
    
    while (read_buffer_.size() >= static_cast<int>(MessageHeader::HEADER_SIZE)) {
        // Try to parse header
        std::vector<uint8_t> header_data(
            read_buffer_.begin(), 
            read_buffer_.begin() + MessageHeader::HEADER_SIZE
        );
        
        auto header_result = deserializeHeader(header_data);
        if (header_result.is_err()) {
            if (sync_debug_enabled()) {
                qInfo() << "SYNC: invalid header, disconnecting:" << QString::fromStdString(header_result.unwrap_err().message);
            }
            emit error(tr("Invalid message header"));
            disconnect();
            return;
        }
        
        auto header = header_result.unwrap();
        const size_t payload_size = static_cast<size_t>(header.length);
        if (sync_debug_enabled()) {
            qInfo() << "SYNC: header rx"
                    << "type=" << type_name(header.type)
                    << "payload_bytes=" << payload_size
                    << "buffered=" << read_buffer_.size()
                    << "state=" << state_name(state_);
        }
        if (payload_size > kMaxMessagePayloadBytes) {
            qWarning() << "SYNC: oversized message header"
                       << "type=" << type_name(header.type)
                       << "payload_bytes=" << payload_size
                       << "buffered=" << read_buffer_.size()
                       << "state=" << state_name(state_)
                       << "peer_endpoint=" << endpoint_label(connect_host_, connect_host_name_,
                                                             connect_port_ != 0 ? connect_port_ : static_cast<uint16_t>(socket_ ? socket_->peerPort() : 0))
                       << "header_hex=" << bytes_to_hex(header_data);
            emit error(tr("Message too large"));
            disconnect();
            return;
        }
        if (payload_size > (std::numeric_limits<size_t>::max() - MessageHeader::HEADER_SIZE)) {
            emit error(tr("Invalid message length"));
            disconnect();
            return;
        }
        const size_t total_size = MessageHeader::HEADER_SIZE + payload_size;
        
        const size_t available = static_cast<size_t>(read_buffer_.size());
        if (available < total_size) {
            // Need more data
            if (sync_debug_enabled()) {
                qInfo() << "SYNC: awaiting more bytes"
                        << "type=" << type_name(header.type)
                        << "need=" << total_size
                        << "have=" << available;
            }
            return;
        }
        
        // Extract payload
        std::vector<uint8_t> payload(
            read_buffer_.begin() + MessageHeader::HEADER_SIZE,
            read_buffer_.begin() + total_size
        );
        
        read_buffer_.remove(0, static_cast<int>(total_size));
        
        // Process based on state
        if (state_ == State::Handshaking) {
            // Handle handshake messages
            if (header.type == MessageType::NoiseMessage1 ||
                header.type == MessageType::NoiseMessage2 ||
                header.type == MessageType::NoiseMessage3) {
                if (sync_debug_enabled()) {
                    qInfo() << "SYNC: handshake rx" << type_name(header.type) << "bytes=" << payload.size();
                }
                processHandshake(header.type, payload);
            } else if (sync_debug_enabled()) {
                qInfo() << "SYNC: ignoring non-handshake msg during handshaking:" << type_name(header.type);
            }
        } else if (state_ == State::Connected) {
            // Decrypt and emit
            if (noise_ && noise_->is_transport_ready()) {
                auto decrypted = noise_->decrypt(payload);
                if (decrypted.is_err()) {
                    emit error(tr("Decryption failed"));
                    continue;
                }
                emit messageReceived(header.type, decrypted.unwrap());
            }
        }
    }
}

void Connection::processHandshake(MessageType type, const std::vector<uint8_t>& payload) {
    if (!noise_) {
        emit error(tr("Noise session not initialized"));
        setState(State::Failed);
        socket_->disconnectFromHost();
        return;
    }

    if (sync_debug_enabled()) {
        qInfo() << "SYNC: processHandshake"
                << "role=" << (noise_role_ == crypto::NoiseRole::Initiator ? "Initiator" : "Responder")
                << "type=" << type_name(type)
                << "payload_bytes=" << payload.size()
                << "peer_endpoint=" << endpoint_label(connect_host_, connect_host_name_,
                                                      connect_port_ != 0 ? connect_port_ : static_cast<uint16_t>(socket_ ? socket_->peerPort() : 0));
    }

    if (type == MessageType::NoiseMessage1 && noise_role_ == crypto::NoiseRole::Responder) {
        auto msg1 = crypto::deserialize_message1(payload);
        if (msg1.is_err()) {
            qWarning() << "SYNC: handshake deserialize NoiseMessage1 failed"
                       << QString::fromStdString(msg1.unwrap_err().message);
            emit error(QString::fromStdString(msg1.unwrap_err().message));
            setState(State::Failed);
            socket_->disconnectFromHost();
            return;
        }

        auto msg2 = noise_->process_message1(msg1.unwrap(), {});
        if (msg2.is_err()) {
            qWarning() << "SYNC: handshake process NoiseMessage1 failed"
                       << QString::fromStdString(msg2.unwrap_err().message);
            emit error(QString::fromStdString(msg2.unwrap_err().message));
            setState(State::Failed);
            socket_->disconnectFromHost();
            return;
        }

        auto msg2_bytes = crypto::serialize_message2(msg2.unwrap());
        sendRaw(MessageType::NoiseMessage2, msg2_bytes);
        return;
    }

    if (type == MessageType::NoiseMessage2 && noise_role_ == crypto::NoiseRole::Initiator) {
        auto msg2 = crypto::deserialize_message2(payload);
        if (msg2.is_err()) {
            qWarning() << "SYNC: handshake deserialize NoiseMessage2 failed"
                       << QString::fromStdString(msg2.unwrap_err().message);
            emit error(QString::fromStdString(msg2.unwrap_err().message));
            setState(State::Failed);
            socket_->disconnectFromHost();
            return;
        }

        auto msg3 = noise_->process_message2(msg2.unwrap(), {});
        if (msg3.is_err()) {
            qWarning() << "SYNC: handshake process NoiseMessage2 failed"
                       << QString::fromStdString(msg3.unwrap_err().message);
            emit error(QString::fromStdString(msg3.unwrap_err().message));
            setState(State::Failed);
            socket_->disconnectFromHost();
            return;
        }

        auto msg3_bytes = crypto::serialize_message3(msg3.unwrap());
        sendRaw(MessageType::NoiseMessage3, msg3_bytes);

        if (noise_->is_transport_ready()) {
            setState(State::Connected);
            if (sync_debug_enabled()) {
                qInfo() << "SYNC: handshake complete (initiator)";
            }
            emit connected();
        }
        return;
    }

    if (type == MessageType::NoiseMessage3 && noise_role_ == crypto::NoiseRole::Responder) {
        auto msg3 = crypto::deserialize_message3(payload);
        if (msg3.is_err()) {
            qWarning() << "SYNC: handshake deserialize NoiseMessage3 failed"
                       << QString::fromStdString(msg3.unwrap_err().message);
            emit error(QString::fromStdString(msg3.unwrap_err().message));
            setState(State::Failed);
            socket_->disconnectFromHost();
            return;
        }

        auto final_payload = noise_->process_message3(msg3.unwrap());
        if (final_payload.is_err()) {
            qWarning() << "SYNC: handshake process NoiseMessage3 failed"
                       << QString::fromStdString(final_payload.unwrap_err().message);
            emit error(QString::fromStdString(final_payload.unwrap_err().message));
            setState(State::Failed);
            socket_->disconnectFromHost();
            return;
        }

        if (noise_->is_transport_ready()) {
            setState(State::Connected);
            if (sync_debug_enabled()) {
                qInfo() << "SYNC: handshake complete (responder)";
            }
            emit connected();
        }
        return;
    }
}

Result<void, Error> Connection::sendRaw(MessageType type, 
                                         const std::vector<uint8_t>& data) {
    MessageHeader header;
    header.type = type;
    header.length = static_cast<uint32_t>(data.size());
    
    auto header_bytes = serializeHeader(header);
    std::vector<uint8_t> frame;
    frame.reserve(header_bytes.size() + data.size());
    frame.insert(frame.end(), header_bytes.begin(), header_bytes.end());
    frame.insert(frame.end(), data.begin(), data.end());

    const auto written = socket_->write(reinterpret_cast<const char*>(frame.data()),
                                        static_cast<qint64>(frame.size()));
    if (written != static_cast<qint64>(frame.size())) {
        return Result<void, Error>::err(
            Error{QStringLiteral("Short socket write (%1/%2)")
                      .arg(written)
                      .arg(frame.size())
                      .toStdString()});
    }
    socket_->flush();

    if (type == MessageType::PagesSnapshot && sync_debug_enabled()) {
        qInfo() << "SYNC: tx frame"
                << "type=" << type_name(type)
                << "payload_bytes=" << data.size()
                << "frame_bytes=" << frame.size()
                << "header_hex=" << bytes_to_hex(header_bytes);
    }

    if (sync_debug_enabled()) {
        qInfo() << "SYNC: tx"
                << "type=" << type_name(type)
                << "payload_bytes=" << data.size()
                << "frame_bytes=" << frame.size()
                << "state=" << state_name(state_)
                << "peer_endpoint=" << endpoint_label(connect_host_, connect_host_name_,
                                                      connect_port_ != 0 ? connect_port_ : static_cast<uint16_t>(socket_ ? socket_->peerPort() : 0))
                << "bytes_to_write=" << socket_->bytesToWrite();
    }
    
    return Result<void, Error>::ok();
}

// ============================================================================
// TransportServer
// ============================================================================

TransportServer::TransportServer(QObject* parent)
    : QObject(parent)
    , server_(std::make_unique<QTcpServer>(this))
{
    connect(server_.get(), &QTcpServer::newConnection,
            this, &TransportServer::onNewConnection);
}

TransportServer::~TransportServer() {
    close();
}

Result<uint16_t, Error> TransportServer::listen(uint16_t port,
                                                const QHostAddress& bindAddress,
                                                bool allowLocalhostFallback) {
    if (server_->listen(bindAddress, port)) {
        return Result<uint16_t, Error>::ok(server_->serverPort());
    }

    const auto primaryError = server_->errorString();
    if (allowLocalhostFallback && bindAddress != QHostAddress::LocalHost) {
        // Fallback for restricted environments where binding to all interfaces is disallowed.
        if (server_->listen(QHostAddress::LocalHost, port)) {
            return Result<uint16_t, Error>::ok(server_->serverPort());
        }

        const auto localhostError = server_->errorString();
        return Result<uint16_t, Error>::err(
            Error{QStringLiteral("%1 (fallback: %2)")
                      .arg(primaryError, localhostError)
                      .toStdString()});
    }

    return Result<uint16_t, Error>::err(Error{primaryError.toStdString()});
}

void TransportServer::close() {
    server_->close();
}

uint16_t TransportServer::port() const {
    return server_->serverPort();
}

QHostAddress TransportServer::address() const {
    return server_->serverAddress();
}

bool TransportServer::isListening() const {
    return server_->isListening();
}

void TransportServer::onNewConnection() {
    while (server_->hasPendingConnections()) {
        QTcpSocket* socket = server_->nextPendingConnection();
        emit newConnection(socket);
    }
}

// ============================================================================
// Serialization
// ============================================================================

std::vector<uint8_t> serializeHeader(const MessageHeader& header) {
    std::vector<uint8_t> data(MessageHeader::HEADER_SIZE);
    
    data[0] = MessageHeader::MAGIC[0];
    data[1] = MessageHeader::MAGIC[1];
    data[2] = MessageHeader::VERSION;
    data[3] = static_cast<uint8_t>(header.type);
    data[4] = (header.length >> 24) & 0xFF;
    data[5] = (header.length >> 16) & 0xFF;
    data[6] = (header.length >> 8) & 0xFF;
    data[7] = header.length & 0xFF;
    
    return data;
}

Result<MessageHeader, Error> deserializeHeader(const std::vector<uint8_t>& data) {
    if (data.size() < MessageHeader::HEADER_SIZE) {
        return Result<MessageHeader, Error>::err(Error{"Header too short"});
    }
    
    if (data[0] != MessageHeader::MAGIC[0] || data[1] != MessageHeader::MAGIC[1]) {
        return Result<MessageHeader, Error>::err(Error{"Invalid magic"});
    }
    
    if (data[2] != MessageHeader::VERSION) {
        return Result<MessageHeader, Error>::err(Error{"Unsupported version"});
    }
    
    MessageHeader header;
    header.type = static_cast<MessageType>(data[3]);
    header.length = (static_cast<uint32_t>(data[4]) << 24) |
                    (static_cast<uint32_t>(data[5]) << 16) |
                    (static_cast<uint32_t>(data[6]) << 8) |
                    static_cast<uint32_t>(data[7]);
    
    return Result<MessageHeader, Error>::ok(header);
}

} // namespace zinc::network
