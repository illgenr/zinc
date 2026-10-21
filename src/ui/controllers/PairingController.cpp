#include "ui/controllers/PairingController.hpp"

namespace zinc::ui {

PairingController::PairingController(QObject* parent)
    : QObject(parent)
    , session_(std::make_unique<network::PairingSession>(this))
{
    connect(session_.get(), &network::PairingSession::stateChanged,
            this, [this]() {
                emit pairingChanged();
                emit statusChanged();
            });
    connect(session_.get(), &network::PairingSession::verificationCodeChanged,
            this, &PairingController::verificationCodeChanged);
}

bool PairingController::isPairing() const {
    return session_->state() == network::PairingSession::PairingState::WaitingForPeer;
}

QString PairingController::verificationCode() const {
    return session_->verificationCode();
}

QString PairingController::status() const {
    switch (session_->state()) {
        case network::PairingSession::PairingState::Idle:
            return tr("Ready");
        case network::PairingSession::PairingState::WaitingForPeer:
            return tr("Waiting for peer...");
    }
    return "";
}

QString PairingController::workspaceId() const {
    return workspace_id_;
}

void PairingController::configureLocalDevice(const QString& deviceName,
                                             const QString& workspaceId,
                                             int listenPort) {
    Q_UNUSED(listenPort)
    device_name_ = deviceName.isEmpty() ? QStringLiteral("This Device") : deviceName; // i18n-ignore: advertised to peers
    workspace_id_ = workspaceId;
    emit workspaceIdChanged();
}

void PairingController::startPairingAsInitiator(const QString& method) {
    network::PairingMethod pm = network::PairingMethod::NumericCode;
    if (method == "passphrase") {
        pm = network::PairingMethod::Passphrase;
    } else if (method == "numeric") {
        pm = network::PairingMethod::NumericCode;
    }
    
    auto keys = crypto::generate_keypair();
    Uuid workspace_id{};
    if (!workspace_id_.isEmpty()) {
        auto parsed = Uuid::parse(workspace_id_.toStdString());
        if (parsed) {
            workspace_id = *parsed;
        }
    }
    session_->startAsInitiator(keys, workspace_id, device_name_, pm);
    workspace_id_ = QString::fromStdString(session_->workspaceId().to_string());
    emit workspaceIdChanged();
}

void PairingController::startPairingAsResponder() {
    auto keys = crypto::generate_keypair();
    session_->startAsResponder(keys, device_name_);
}

void PairingController::submitCode(const QString& code) {
    session_->submitCode(code);
    workspace_id_ = QString::fromStdString(session_->workspaceId().to_string());
    emit workspaceIdChanged();
}

void PairingController::cancel() {
    session_->cancel();
}

} // namespace zinc::ui
