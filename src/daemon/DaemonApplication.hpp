#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>

#include <memory>

#include "daemon/DaemonConfig.hpp"
#include "daemon/DaemonControlProtocol.hpp"
#include "ui/application/ApplicationApiServiceHost.hpp"

namespace zinc::ui {
class DataStore;
class DataStoreServices;
class SyncController;
class SyncServicePolicy;
}

namespace zinc::daemon {

class AutoExportManager;
class DaemonControlServer;

/**
 * DaemonApplication - Headless service lifecycle owner for `zincd`.
 */
class DaemonApplication : public QObject {
    Q_OBJECT

public:
    enum class LifecycleState {
        Starting,
        Ready,
        Stopping,
        Failed,
    };

    [[nodiscard]] static QString stateName(LifecycleState state);

    explicit DaemonApplication(DaemonConfig config, QObject* parent = nullptr);
    ~DaemonApplication() override;

    DaemonApplication(const DaemonApplication&) = delete;
    DaemonApplication& operator=(const DaemonApplication&) = delete;

    bool start(QString* errorMessage = nullptr, int* exitCode = nullptr);
    void requestShutdown(const QString& reason = QStringLiteral("shutdown"), int exitCode = kExitOk);

    [[nodiscard]] LifecycleState state() const { return state_; }
    [[nodiscard]] int exitCode() const { return exitCode_; }
    [[nodiscard]] QString canonicalWorkspace() const { return canonicalWorkspace_; }
    [[nodiscard]] QString scopeKey() const { return scopeKey_; }
    [[nodiscard]] QString apiSocketPath() const { return apiHost_.socketPath(); }
    [[nodiscard]] QString controlSocketPath() const { return controlSocketPath_; }
    [[nodiscard]] const DaemonConfig& config() const { return config_; }

private:
    ControlResponse handleControlCommand(const ControlRequest& request);
    ControlResponse handleShareCommand(const ControlRequest& request);
    void teardown(const QString& reason);

    DaemonConfig config_;
    LifecycleState state_ = LifecycleState::Starting;
    int exitCode_ = kExitOk;
    bool shuttingDown_ = false;
    QString canonicalWorkspace_;
    QString scopeKey_;
    QString controlSocketPath_;
    QElapsedTimer uptime_;
    QTimer shutdownTimer_;
    zinc::ui::ApplicationApiServiceHost apiHost_;
    std::unique_ptr<DaemonControlServer> controlServer_;
    std::unique_ptr<zinc::ui::DataStore> store_;
    std::unique_ptr<zinc::ui::DataStoreServices> services_;
    std::unique_ptr<zinc::ui::SyncController> syncController_;
    std::unique_ptr<zinc::ui::SyncServicePolicy> syncPolicy_;
    std::unique_ptr<AutoExportManager> autoExportManager_;
};

} // namespace zinc::daemon
