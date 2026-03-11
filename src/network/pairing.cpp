#include "network/pairing.hpp"

namespace zinc::network {
namespace {

Uuid deriveWorkspaceIdFromSecret(const QString& secret) {
    const auto bytes = secret.toUtf8();
    const auto hashed = crypto::hash(
        std::vector<uint8_t>(bytes.begin(), bytes.end()),
        static_cast<size_t>(Uuid::BYTE_SIZE));

    Uuid::Bytes uuid_bytes{};
    for (size_t i = 0; i < uuid_bytes.size() && i < hashed.size(); ++i) {
        uuid_bytes[i] = hashed[i];
    }

    uuid_bytes[6] = (uuid_bytes[6] & 0x0F) | 0x50;
    uuid_bytes[8] = (uuid_bytes[8] & 0x3F) | 0x80;

    return Uuid(uuid_bytes);
}

} // namespace

PairingSession::PairingSession(QObject* parent)
    : QObject(parent)
{
}

PairingSession::~PairingSession() {
    cancel();
}

void PairingSession::startAsInitiator(const crypto::KeyPair& identity,
                                      const Uuid& workspace_id,
                                      const QString& device_name,
                                      PairingMethod method) {
    identity_ = identity;
    workspace_id_ = workspace_id;
    device_name_ = device_name;
    method_ = method;

    // Generate ephemeral keys for this session even though pairing currently
    // stays local to the controller. This preserves the session shape for
    // future transport-backed manual verification.
    ephemeral_keys_ = crypto::generate_keypair();

    generateVerificationCode();

    if (method_ == PairingMethod::NumericCode) {
        workspace_id_ = deriveWorkspaceIdFromSecret(QStringLiteral("code:") + verification_code_);
    } else if (method_ == PairingMethod::Passphrase) {
        workspace_id_ = Uuid{};
    }

    setState(PairingState::WaitingForPeer);
}

void PairingSession::startAsResponder(const crypto::KeyPair& identity,
                                      const QString& device_name) {
    identity_ = identity;
    device_name_ = device_name;
    method_ = PairingMethod::NumericCode;

    ephemeral_keys_ = crypto::generate_keypair();
    setState(PairingState::WaitingForPeer);
}

void PairingSession::submitCode(const QString& code) {
    if (state_ != PairingState::WaitingForPeer) {
        return;
    }

    verification_code_ = code;
    emit verificationCodeChanged();

    if (method_ == PairingMethod::NumericCode) {
        workspace_id_ = deriveWorkspaceIdFromSecret(QStringLiteral("code:") + verification_code_);
    } else if (method_ == PairingMethod::Passphrase) {
        workspace_id_ = deriveWorkspaceIdFromSecret(QStringLiteral("pass:") + verification_code_);
    }

    setState(PairingState::WaitingForPeer);
}

void PairingSession::cancel() {
    if (state_ != PairingState::Idle && state_ != PairingState::Complete) {
        setState(PairingState::Idle);
    }
}

void PairingSession::setState(PairingState state) {
    if (state_ != state) {
        state_ = state;
        emit stateChanged(state);
    }
}

void PairingSession::generateVerificationCode() {
    if (method_ == PairingMethod::NumericCode) {
        verification_code_ = QString::fromStdString(crypto::generate_pairing_code());
    } else {
        verification_code_.clear();
    }
    emit verificationCodeChanged();
}

} // namespace zinc::network
