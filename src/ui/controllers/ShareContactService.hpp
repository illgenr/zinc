#pragma once

#include "ui/controllers/DirectSharePayload.hpp"

#include <QHash>
#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVariantList>

#include <functional>
#include <optional>

namespace zinc::ui {

class DataStore;
class SyncController;

/**
 * ShareContactService - Exchanges shared pages with every shared contact (another user's device).
 *
 * Contact sharing is separate from workspace sync: only pages granted to a contact (page or
 * notebook grants) travel, over the contact's direct-share channel on a pairing-only connection.
 * The desktop app and zincd both run this; the handshake that creates a contact stays with the
 * caller (dialogs on desktop, SyncServicePolicy in the daemon).
 */
class ShareContactService : public QObject {
    Q_OBJECT
    Q_PROPERTY(QObject* syncController READ syncControllerObject WRITE setSyncControllerObject NOTIFY syncControllerChanged)
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    Q_PROPERTY(bool debugLogging READ debugLogging WRITE setDebugLogging NOTIFY debugLoggingChanged)
    Q_PROPERTY(QVariantList contacts READ contactsVariantList NOTIFY contactsChanged)

public:
    static constexpr int kSendDebounceMs = 250;
    // Sends one payload to a contact; true when it went out. The default sends through
    // SyncController::sendDirectSharePayload. Tests replace it to capture payloads.
    using PayloadSender = std::function<bool(const QString& contactId,
                                             const QString& shareChannelId,
                                             const QString& jsonPayload)>;

    explicit ShareContactService(QObject* parent = nullptr);
    explicit ShareContactService(SyncController* controller, QObject* parent = nullptr);
    ~ShareContactService() override;

    [[nodiscard]] SyncController* syncController() const;
    void setSyncController(SyncController* controller);
    [[nodiscard]] QObject* syncControllerObject() const;
    void setSyncControllerObject(QObject* controller);

    [[nodiscard]] bool enabled() const { return enabled_; }
    void setEnabled(bool enabled);
    [[nodiscard]] bool debugLogging() const { return debug_logging_; }
    void setDebugLogging(bool enabled);
    // An empty sender restores the default.
    void setPayloadSender(PayloadSender sender) { payload_sender_ = std::move(sender); }

    [[nodiscard]] QList<direct_share::ShareContact> contacts() const;
    [[nodiscard]] QVariantList contactsVariantList() const;
    [[nodiscard]] std::optional<direct_share::ShareContact> contact(const QString& contactId) const;

    // Reloads contacts from the store; a new contact or a changed route connects to it.
    Q_INVOKABLE void refreshContacts();
    // Sends the contact's shared pages and pending revocations now. False when nothing went out.
    Q_INVOKABLE bool sendPages(const QString& contactId);
    // Applies a payload received on the contact's channel. False when it was not accepted.
    Q_INVOKABLE bool applyPayload(const QString& contactId,
                                  const QString& shareChannelId,
                                  const QString& jsonPayload);
    // Opens a pairing-only connection to the contact's stored endpoint (no-op if one is open).
    Q_INVOKABLE bool connectContact(const QString& contactId);
    // True when a connection to the contact has finished its Hello and can carry payloads.
    [[nodiscard]] Q_INVOKABLE bool isContactReady(const QString& contactId) const;

signals:
    void syncControllerChanged();
    void enabledChanged();
    void debugLoggingChanged();
    void contactsChanged();
    void pagesSent(const QString& contactId);
    void pagesReceived(const QString& contactId);

private:
    struct ContactState {
        direct_share::ShareContact contact;
        std::optional<QString> sentAvatarHash;
    };

    void rewire();
    void disconnectAll();
    [[nodiscard]] DataStore* store() const;
    [[nodiscard]] bool active() const;
    void scheduleSendAll(const QString& exceptContactId = {});
    void flushScheduledSends();
    void onPeerHelloReceived(const QString& deviceId, const QString& deviceName, const QString& host, int port);

    QPointer<SyncController> controller_;
    QPointer<DataStore> store_;
    QList<QMetaObject::Connection> connections_;
    QMetaObject::Connection controller_store_connection_;
    QHash<QString, ContactState> contacts_;
    QStringList contact_order_;
    QSet<QString> scheduled_;
    QString applying_contact_id_;
    QTimer send_timer_;
    PayloadSender payload_sender_;
    bool enabled_ = true;
    bool debug_logging_ = false;
};

} // namespace zinc::ui
