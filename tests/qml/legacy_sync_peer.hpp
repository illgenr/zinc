#pragma once

// A scripted stand-in for a Zinc client released before paired-device trust (2.0.0-2.2.0), for
// mixed-version tests. It speaks the real transport, and copies the legacy Hello and pairing
// rules from SyncManager at that release:
// - sends its Hello as soon as the connection is up, with its own workspace name and no
//   `pairedTrust`;
// - disconnects when the peer's Hello `ws` differs from its own name, unless the connection is a
//   pairing bootstrap (pairing-only on either side, or inbound with either name empty);
// - a pairing request proposing its own name from a trusted peer is accepted without a prompt;
//   any other request waits for acceptPendingRequest(), which adopts the proposed name the way the
//   legacy Accept button called configure();
// - a requester without a name sends `joinWorkspace` and joins the name in an accepted response.

#include "core/types.hpp"
#include "crypto/keys.hpp"
#include "network/hello_policy.hpp"
#include "network/transport.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QTcpSocket>

#include <map>
#include <memory>
#include <optional>
#include <set>

namespace zinc::test {

class LegacySyncPeer : public QObject {
public:
    struct Link {
        std::unique_ptr<network::Connection> connection;
        bool inbound = false;
        bool pairing_only = false;
        bool hello_received = false;
        bool syncing = false;
        std::optional<Uuid> remote_id;
    };

    LegacySyncPeer(const QString& workspace, const QString& device_name, int schema)
        : id(Uuid::generate()), workspace_name(workspace), name(device_name), schema_version(schema),
          keys_(crypto::generate_keypair()) {
        connect(&server_, &network::TransportServer::newConnection, this, [this](QTcpSocket* socket) {
            auto link = std::make_unique<Link>();
            link->inbound = true;
            link->connection = std::make_unique<network::Connection>(this);
            wire(*link);
            link->connection->acceptConnection(socket, keys_);
            links_.push_back(std::move(link));
        });
    }

    ~LegacySyncPeer() override {
        // Closing a connection emits disconnected(); keep it away from this half-destroyed peer.
        for (auto& link : links_) {
            if (link->connection) QObject::disconnect(link->connection.get(), nullptr, this, nullptr);
        }
    }

    bool start() { return server_.listen(0).is_ok() && server_.port() != 0; }
    [[nodiscard]] uint16_t port() const { return server_.port(); }

    void dial(uint16_t port, bool pairing_only = false) {
        auto link = std::make_unique<Link>();
        link->pairing_only = pairing_only;
        link->connection = std::make_unique<network::Connection>(this);
        wire(*link);
        link->connection->connectToPeer(QStringLiteral("127.0.0.1"), port, keys_);
        links_.push_back(std::move(link));
    }

    // Legacy request: propose this device's name, or ask to join when it has none.
    bool sendPairingRequest(const Uuid& peer) {
        auto* link = linkTo(peer);
        if (!link) return false;
        QJsonObject obj = baseSnapshot();
        obj["workspaceId"] = workspace_name;
        obj["workspaceProposal"] = workspace_name;
        obj["workspaceDecisionLocked"] = false;
        if (workspace_name.trimmed().isEmpty()) obj["joinWorkspace"] = true;
        obj["deviceName"] = name;
        return send(*link, network::MessageType::PagesSnapshot, obj);
    }

    // The legacy incoming-request Accept: adopt the requested name, then respond.
    bool acceptPendingRequest() {
        if (!pending_request_from || !pending_request) return false;
        const auto ws = pending_request->value("workspaceProposal").toString().trimmed();
        if (!ws.isEmpty() && ws != workspace_name) {
            workspace_name = ws;
            ++name_changes;
        }
        trusted.insert(*pending_request_from);
        return respond(*pending_request_from, true, ws);
    }

    [[nodiscard]] bool isSyncingWith(const Uuid& peer) const {
        for (const auto& link : links_) {
            if (link->syncing && link->remote_id == peer && link->connection && link->connection->isConnected()) {
                return true;
            }
        }
        return false;
    }

    // Identity and the legacy state that the tests inspect or change.
    Uuid id;
    QString workspace_name;
    QString name;
    int schema_version;
    std::set<Uuid> trusted;

    // What the peer saw.
    QStringList hello_ws_received;
    int mismatch_disconnects = 0;
    int name_changes = 0;
    bool unpair_received = false;
    std::optional<Uuid> pending_request_from;
    std::optional<QJsonObject> pending_request;
    std::optional<QJsonObject> pairing_response;
    int auto_accepted_requests = 0;

private:
    static QJsonObject baseSnapshot() {
        QJsonObject obj;
        obj["v"] = 3;
        obj["full"] = false;
        obj["pages"] = QJsonArray();
        obj["deletedPages"] = QJsonArray();
        obj["notebooks"] = QJsonArray();
        obj["deletedNotebooks"] = QJsonArray();
        obj["attachments"] = QJsonArray();
        return obj;
    }

    static bool send(Link& link, network::MessageType type, const QJsonObject& obj) {
        const auto bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
        return link.connection && link.connection->isConnected() &&
               link.connection->send(type, std::vector<uint8_t>(bytes.begin(), bytes.end())).is_ok();
    }

    bool respond(const Uuid& peer, bool accepted, const QString& ws) {
        auto* link = linkTo(peer);
        if (!link) return false;
        QJsonObject obj = baseSnapshot();
        obj["workspaceId"] = ws;
        obj["workspaceProposal"] = ws;
        obj["workspaceDecisionLocked"] = accepted;
        obj["deviceName"] = name;
        if (!accepted) {
            obj["pairingRejected"] = true;
            obj["pairingRejectReason"] = QStringLiteral("rejected");
        }
        return send(*link, network::MessageType::PagesSnapshot, obj);
    }

    Link* linkTo(const Uuid& peer) {
        for (auto& link : links_) {
            if (link->remote_id == peer && link->connection && link->connection->isConnected()) return link.get();
        }
        return nullptr;
    }

    Link* linkFor(const network::Connection* connection) {
        for (auto& link : links_) {
            if (link->connection.get() == connection) return link.get();
        }
        return nullptr;
    }

    void wire(Link& link) {
        auto* conn = link.connection.get();
        connect(conn, &network::Connection::connected, this, [this, conn]() {
            auto* l = linkFor(conn);
            if (!l) return;
            QJsonObject hello;
            hello["id"] = QString::fromStdString(id.to_string());
            hello["ws"] = workspace_name;
            hello["wsName"] = workspace_name;
            hello["name"] = name;
            hello["port"] = static_cast<int>(server_.port());
            hello["clientVersion"] = QStringLiteral("2.2.0");
            hello["dbSchemaVersion"] = schema_version;
            hello["pairingOnly"] = l->pairing_only;
            send(*l, network::MessageType::Hello, hello);
        });
        connect(conn, &network::Connection::disconnected, this, [this, conn]() {
            if (auto* l = linkFor(conn)) l->syncing = false;
        });
        connect(conn, &network::Connection::messageReceived, this,
                [this, conn](network::MessageType type, const std::vector<uint8_t>& payload) {
                    auto* l = linkFor(conn);
                    if (!l) return;
                    const auto doc = QJsonDocument::fromJson(
                        QByteArray(reinterpret_cast<const char*>(payload.data()), static_cast<int>(payload.size())));
                    const auto obj = doc.object();
                    if (type == network::MessageType::Hello) handleHello(*l, obj);
                    else if (type == network::MessageType::Unpair && l->hello_received) unpair_received = true;
                    else if (type == network::MessageType::PagesSnapshot) handleSnapshot(*l, obj);
                });
    }

    void handleHello(Link& link, const QJsonObject& obj) {
        const auto remote = Uuid::parse(obj.value("id").toString().toStdString());
        const auto ws = obj.value("ws").toString().trimmed();
        if (!remote) return;
        hello_ws_received << ws;
        link.pairing_only = link.pairing_only || obj.value("pairingOnly").toBool(false);
        const auto localKey = network::normalize_workspace_name(workspace_name);
        const auto remoteKey = network::normalize_workspace_name(ws);
        if (localKey != remoteKey) {
            const bool bootstrap = link.pairing_only ||
                                   (link.inbound && (localKey.isEmpty() || remoteKey.isEmpty()));
            if (!bootstrap) {
                ++mismatch_disconnects;
                link.connection->disconnect();
                return;
            }
        }
        link.remote_id = *remote;
        link.hello_received = true;
        if (!link.pairing_only && localKey == remoteKey && trusted.count(*remote) > 0) {
            link.syncing = true;
        }
    }

    void handleSnapshot(Link& link, const QJsonObject& obj) {
        if (!link.remote_id) return;
        const bool locked = obj.value("workspaceDecisionLocked").toBool(false);
        const bool rejected = obj.value("pairingRejected").toBool(false);
        const auto proposal = obj.value("workspaceProposal").toString().trimmed();
        if (!proposal.isEmpty() && !locked && !rejected) {
            const auto localKey = network::normalize_workspace_name(workspace_name);
            if (!localKey.isEmpty() && network::normalize_workspace_name(proposal) == localKey &&
                trusted.count(*link.remote_id) > 0) {
                ++auto_accepted_requests;
                respond(*link.remote_id, true, proposal);
                return;
            }
            pending_request_from = link.remote_id;
            pending_request = obj;
            return;
        }
        if (locked || rejected) {
            pairing_response = obj;
            const auto ws = proposal.isEmpty() ? obj.value("workspaceId").toString().trimmed() : proposal;
            if (locked && !rejected) {
                trusted.insert(*link.remote_id);
                // A device without a name joins the one it was accepted into.
                if (workspace_name.trimmed().isEmpty() && !ws.isEmpty()) {
                    workspace_name = ws;
                    ++name_changes;
                }
            }
        }
    }

    network::TransportServer server_;
    crypto::KeyPair keys_;
    std::vector<std::unique_ptr<Link>> links_;
};

} // namespace zinc::test
