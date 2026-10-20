#pragma once

#include "network/pairing.hpp"
#include <QObject>
#include <QQmlEngine>

namespace zinc::ui {

/**
 * PairingController - Controller for device pairing UI.
 */
class PairingController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    
    Q_PROPERTY(bool pairing READ isPairing NOTIFY pairingChanged)
    Q_PROPERTY(QString verificationCode READ verificationCode NOTIFY verificationCodeChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString workspaceId READ workspaceId NOTIFY workspaceIdChanged)
    
public:
    explicit PairingController(QObject* parent = nullptr);
    
    [[nodiscard]] bool isPairing() const;
    [[nodiscard]] QString verificationCode() const;
    [[nodiscard]] QString status() const;
    [[nodiscard]] QString workspaceId() const;
    
    Q_INVOKABLE void configureLocalDevice(const QString& deviceName,
                                          const QString& workspaceId,
                                          int listenPort);
    Q_INVOKABLE void startPairingAsInitiator(const QString& method);
    Q_INVOKABLE void startPairingAsResponder();
    Q_INVOKABLE void submitCode(const QString& code);
    Q_INVOKABLE void cancel();

signals:
    void pairingChanged();
    void verificationCodeChanged();
    void statusChanged();
    void workspaceIdChanged();

private:
    std::unique_ptr<network::PairingSession> session_;
    QString status_;
    QString workspace_id_;
    QString device_name_ = "This Device"; // i18n-ignore: advertised to peers
};

} // namespace zinc::ui
