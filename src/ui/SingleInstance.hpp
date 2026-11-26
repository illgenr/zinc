#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

class QLocalServer;

namespace zinc::ui::single_instance {

// Local socket name for one Zinc profile. `scope` identifies the profile (user, settings location,
// application name); it is hashed so no path or user name appears in the socket name.
QString serverName(const QString& scope);

// The scope for this process: the user's config location and application name.
QString currentScope();

// Sends `message` to the instance listening on `name` and waits for its acknowledgement.
// False when no instance answers within `timeoutMs`, in which case the caller starts normally.
bool forwardMessage(const QString& name, const QByteArray& message, int timeoutMs = 1500);

// Listens for messages from later launches of the same profile.
class Server : public QObject {
    Q_OBJECT

public:
    explicit Server(QObject* parent = nullptr);
    ~Server() override;

    // Removes a stale socket left by a crashed instance and listens on `name`.
    bool listen(const QString& name);

signals:
    void messageReceived(const QByteArray& message);

private:
    QLocalServer* server_;
};

} // namespace zinc::ui::single_instance
