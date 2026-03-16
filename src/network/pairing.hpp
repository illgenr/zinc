#pragma once

#include "core/types.hpp"
#include "crypto/keys.hpp"
#include <QObject>
#include <QString>
#include <QHostAddress>
#include <memory>

namespace zinc::network {

/**
 * PairingMethod - Supported pairing methods.
 */
enum class PairingMethod {
    NumericCode, // Enter 6-digit code
    Passphrase   // Enter passphrase
};

/**
 * PairingInfo - Information exchanged during pairing.
 */
struct PairingInfo {
    Uuid device_id;
    Uuid workspace_id;
    QString device_name;
    crypto::PublicKey public_key;
    QHostAddress address;
    uint16_t port;
    QString verification_code;  // 6-digit code or passphrase
    PairingMethod method;
};

/**
 * PairingSession - Code/workspace derivation for pairing.
 *
 * Generates 6-digit codes and derives workspace IDs from codes/passphrases.
 * Actual connection and workspace exchange happen via SyncController + PagesSnapshot.
 */
class PairingSession : public QObject {
    Q_OBJECT

    Q_PROPERTY(PairingState state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString verificationCode READ verificationCode NOTIFY verificationCodeChanged)

public:
    enum class PairingState {
        Idle,
        WaitingForPeer
    };
    Q_ENUM(PairingState)
    
    explicit PairingSession(QObject* parent = nullptr);
    ~PairingSession() override;
    
    /**
     * Start pairing as initiator.
     */
    Q_INVOKABLE void startAsInitiator(const crypto::KeyPair& identity,
                                      const Uuid& workspace_id,
                                      const QString& device_name,
                                      PairingMethod method);
    
    /**
     * Start pairing as responder (scan/enter code from other device).
     */
    Q_INVOKABLE void startAsResponder(const crypto::KeyPair& identity,
                                      const QString& device_name);
    
    /**
     * Submit verification code (for numeric code or passphrase methods).
     */
    Q_INVOKABLE void submitCode(const QString& code);

    /**
     * Cancel the pairing session.
     */
    Q_INVOKABLE void cancel();
    
    /**
     * Get the verification code (6-digit or passphrase).
     */
    [[nodiscard]] QString verificationCode() const { return verification_code_; }
    
    /**
     * Get the current state.
     */
    [[nodiscard]] PairingState state() const { return state_; }

    /**
     * Get the workspace id for this session.
     */
    [[nodiscard]] const Uuid& workspaceId() const { return workspace_id_; }

signals:
    void stateChanged(PairingState state);
    void verificationCodeChanged();

private:
    void setState(PairingState state);
    void generateVerificationCode();
    
    PairingState state_ = PairingState::Idle;
    PairingMethod method_;
    
    crypto::KeyPair identity_;
    Uuid workspace_id_;
    QString device_name_;
    
    QString verification_code_;

    // Ephemeral keys for this pairing session
    crypto::KeyPair ephemeral_keys_;
};

} // namespace zinc::network

Q_DECLARE_METATYPE(zinc::network::PairingSession::PairingState)
