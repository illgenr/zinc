#pragma once

#include "mcp/BackendInterface.hpp"
#include "mcp/LaunchConfig.hpp"

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QTimer>

#include <functional>
#include <memory>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/types.h>
#endif

namespace zinc::mcp {

class ZincBackend final : public QObject, public BackendAdapter {
    Q_OBJECT

public:
    explicit ZincBackend(ResolvedLaunchConfig config, QObject* parent = nullptr);
    ~ZincBackend() override;

    ZincBackend(const ZincBackend&) = delete;
    ZincBackend& operator=(const ZincBackend&) = delete;

    void invoke(const BackendRequest& request, std::function<void(BackendResponse)> onDone) override;
    void cancelActive(std::function<void()> onCleanedUp) override;
    [[nodiscard]] bool isBusy() const override;
    void setMaxResponseBytes(qint64 maxBytes) override;

private:
    enum class State { Idle, Running, Terminating };

    void beginTermination(const BackendResponse& syntheticResponse, bool fromCancel);
    void onProcessReadyReadStdout();
    void onProcessReadyReadStderr();
    void onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void onProcessError(QProcess::ProcessError error);
    void onTimeout();
    void onGraceExpired();
    void onKillBackstop();
    void completeCall(const BackendResponse& response);
    void terminateProcessGroup();
    void killProcessGroup();
    void releaseProcessGroup();

    ResolvedLaunchConfig config_;
    qint64 maxResponseBytes_ = 8 * 1024 * 1024 + 65536;

    State state_ = State::Idle;
    std::unique_ptr<QProcess> process_;
    QByteArray stdoutBuf_;
    qint64 stderrBytes_ = 0;
    bool stdoutOverflow_ = false;
    bool cancelRequested_ = false;
    BackendResponse pendingTerminationResponse_;
    std::function<void(BackendResponse)> onDone_;
    std::function<void()> onCleanedUp_;

    QTimer timeoutTimer_;
    QTimer graceTimer_;
    QTimer backstopTimer_;

#if defined(Q_OS_WIN)
    HANDLE jobHandle_ = nullptr;
#else
    pid_t pgid_ = 0;
#endif
};

} // namespace zinc::mcp
