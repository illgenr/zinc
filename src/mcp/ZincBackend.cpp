#include "mcp/ZincBackend.hpp"

#include <QStringList>

#include <algorithm>

#if !defined(Q_OS_WIN)
#include <cerrno>
#include <csignal>
#include <unistd.h>
#endif

namespace zinc::mcp {

namespace {

constexpr qint64 kMinMaxResponseBytes = 65536;
constexpr qint64 kMaxMaxResponseBytes = 16 * 1024 * 1024;
constexpr qint64 kMaxStderrBytes = 64 * 1024;
constexpr int kKillBackstopMs = 2000;

BackendResponse makeBackendError(const QString& code, const QString& message, const QJsonObject& details = {}) {
    BackendResponse r;
    r.ok = false;
    r.errorCode = code;
    r.errorMessage = message;
    r.errorDetails = details;
    return r;
}

} // namespace

ZincBackend::ZincBackend(ResolvedLaunchConfig config, QObject* parent)
    : QObject(parent), config_(std::move(config)) {
    timeoutTimer_.setSingleShot(true);
    graceTimer_.setSingleShot(true);
    backstopTimer_.setSingleShot(true);
    connect(&timeoutTimer_, &QTimer::timeout, this, &ZincBackend::onTimeout);
    connect(&graceTimer_, &QTimer::timeout, this, &ZincBackend::onGraceExpired);
    connect(&backstopTimer_, &QTimer::timeout, this, &ZincBackend::onKillBackstop);
}

ZincBackend::~ZincBackend() {
    timeoutTimer_.stop();
    graceTimer_.stop();
    backstopTimer_.stop();
    if (process_) {
        process_->disconnect(this);
        killProcessGroup();
        if (process_->state() != QProcess::NotRunning) {
            process_->kill();
            process_->waitForFinished(1000);
        }
        process_.reset();
    }
    releaseProcessGroup();
}

bool ZincBackend::isBusy() const {
    return state_ != State::Idle;
}

void ZincBackend::setMaxResponseBytes(qint64 maxBytes) {
    maxResponseBytes_ = std::clamp(maxBytes, kMinMaxResponseBytes, kMaxMaxResponseBytes);
}

void ZincBackend::invoke(const BackendRequest& request, std::function<void(BackendResponse)> onDone) {
    if (state_ != State::Idle) {
        onDone(makeBackendError(QStringLiteral("backend-busy"),
                                QStringLiteral("Another Zinc backend request is already in progress.")));
        return;
    }

    state_ = State::Running;
    stdoutBuf_.clear();
    stderrBytes_ = 0;
    stdoutOverflow_ = false;
    cancelRequested_ = false;
    onDone_ = std::move(onDone);
    onCleanedUp_ = nullptr;

    process_ = std::make_unique<QProcess>();
    process_->setProcessChannelMode(QProcess::SeparateChannels);

#if !defined(Q_OS_WIN)
    process_->setChildProcessModifier([] { ::setpgid(0, 0); });
#endif

    connect(process_.get(), &QProcess::readyReadStandardOutput, this, &ZincBackend::onProcessReadyReadStdout);
    connect(process_.get(), &QProcess::readyReadStandardError, this, &ZincBackend::onProcessReadyReadStderr);
    connect(process_.get(), &QProcess::finished, this, &ZincBackend::onProcessFinished);
    connect(process_.get(), &QProcess::errorOccurred, this, &ZincBackend::onProcessError);

    QStringList args{QStringLiteral("api")};
    if (config_.dbPath.has_value()) {
        args << QStringLiteral("--db") << *config_.dbPath;
    }

    const QByteArray payload = serializeBackendRequest(request);
    timeoutTimer_.start(config_.backendTimeoutMs);
    process_->start(config_.zincExecutable, args, QIODevice::ReadWrite);
    if (!process_) {
        return;
    }

    const qint64 pid = process_->processId();
    if (pid > 0) {
#if defined(Q_OS_WIN)
        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        if (job) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
            limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            HANDLE procHandle = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
            if (SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits)
                && procHandle && AssignProcessToJobObject(job, procHandle)) {
                jobHandle_ = job;
            } else {
                CloseHandle(job);
            }
            if (procHandle) {
                CloseHandle(procHandle);
            }
        }
#else
        pgid_ = static_cast<pid_t>(pid);
#endif
    }

    if (process_->state() != QProcess::NotRunning) {
        process_->write(payload);
        process_->closeWriteChannel();
    }
}

void ZincBackend::cancelActive(std::function<void()> onCleanedUp) {
    if (state_ == State::Idle) {
        if (onCleanedUp) {
            onCleanedUp();
        }
        return;
    }
    onCleanedUp_ = std::move(onCleanedUp);
    if (state_ == State::Terminating) {
        cancelRequested_ = true;
        return;
    }
    beginTermination(makeBackendError(QStringLiteral("cancelled"), QStringLiteral("The request was cancelled.")), true);
}

void ZincBackend::onProcessReadyReadStdout() {
    if (!process_ || state_ != State::Running) {
        return;
    }
    const QByteArray chunk = process_->readAllStandardOutput();
    if (chunk.isEmpty()) {
        return;
    }
    if (stdoutBuf_.size() + chunk.size() > maxResponseBytes_) {
        stdoutBuf_.clear();
        stdoutOverflow_ = true;
        beginTermination(
            makeBackendError(QStringLiteral("limit-exceeded"),
                             QStringLiteral("Zinc backend response exceeded the maximum frame limit."),
                             QJsonObject{{QStringLiteral("limit"), QStringLiteral("maxFrameBytes")},
                                         {QStringLiteral("max"), maxResponseBytes_}}),
            false);
        return;
    }
    stdoutBuf_.append(chunk);
}

void ZincBackend::onProcessReadyReadStderr() {
    if (!process_) {
        return;
    }
    // Drain stderr so the child cannot block on a full pipe, while keeping diagnostics off MCP stdout
    // and never logging note content or queries.
    const QByteArray chunk = process_->readAllStandardError();
    stderrBytes_ = std::min<qint64>(kMaxStderrBytes, stderrBytes_ + chunk.size());
}

void ZincBackend::onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    timeoutTimer_.stop();
    graceTimer_.stop();
    backstopTimer_.stop();

    if (state_ == State::Terminating) {
        // Ensure any grandchild in the process group is also terminated.
        killProcessGroup();
        completeCall(pendingTerminationResponse_);
        return;
    }

    if (process_) {
        const QByteArray tail = process_->readAllStandardOutput();
        if (!tail.isEmpty()) {
            if (stdoutBuf_.size() + tail.size() > maxResponseBytes_) {
                stdoutBuf_.clear();
                stdoutOverflow_ = true;
            } else {
                stdoutBuf_.append(tail);
            }
        }
    }

    if (stdoutOverflow_) {
        completeCall(makeBackendError(QStringLiteral("limit-exceeded"),
                                      QStringLiteral("Zinc backend response exceeded the maximum frame limit.")));
        return;
    }

    if (const auto parsed = parseBackendResponse(stdoutBuf_)) {
        completeCall(*parsed);
        return;
    }

    if (exitStatus == QProcess::CrashExit) {
        completeCall(makeBackendError(QStringLiteral("backend-unavailable"),
                                      QStringLiteral("The Zinc backend process crashed before returning a response.")));
        return;
    }

    completeCall(makeBackendError(QStringLiteral("backend-protocol-error"),
                                  QStringLiteral("The Zinc backend returned an invalid response."),
                                  QJsonObject{{QStringLiteral("exitCode"), exitCode}}));
}

void ZincBackend::onProcessError(QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart && state_ == State::Running) {
        timeoutTimer_.stop();
        graceTimer_.stop();
        backstopTimer_.stop();
        completeCall(makeBackendError(QStringLiteral("backend-unavailable"),
                                      QStringLiteral("Failed to start the Zinc backend executable.")));
    }
}

void ZincBackend::onTimeout() {
    if (state_ != State::Running) {
        return;
    }
    beginTermination(
        makeBackendError(QStringLiteral("backend-timeout"),
                         QStringLiteral("The Zinc backend request timed out after %1 ms.").arg(config_.backendTimeoutMs),
                         QJsonObject{{QStringLiteral("timeoutMs"), config_.backendTimeoutMs}}),
        false);
}

void ZincBackend::beginTermination(const BackendResponse& syntheticResponse, bool fromCancel) {
    if (state_ != State::Running) {
        return;
    }
    timeoutTimer_.stop();
    state_ = State::Terminating;
    cancelRequested_ = fromCancel;
    pendingTerminationResponse_ = syntheticResponse;

    if (!process_ || process_->state() == QProcess::NotRunning) {
        killProcessGroup();
        completeCall(pendingTerminationResponse_);
        return;
    }

    terminateProcessGroup();
    if (process_->state() != QProcess::NotRunning) {
        process_->terminate();
    }
    graceTimer_.start(config_.shutdownGraceMs);
}

void ZincBackend::onGraceExpired() {
    if (state_ != State::Terminating) {
        return;
    }
    killProcessGroup();
    if (process_ && process_->state() != QProcess::NotRunning) {
        process_->kill();
        backstopTimer_.start(kKillBackstopMs);
    } else {
        completeCall(pendingTerminationResponse_);
    }
}

void ZincBackend::onKillBackstop() {
    if (state_ != State::Terminating) {
        return;
    }
    killProcessGroup();
    completeCall(pendingTerminationResponse_);
}

void ZincBackend::completeCall(const BackendResponse& response) {
    timeoutTimer_.stop();
    graceTimer_.stop();
    backstopTimer_.stop();

    if (process_) {
        process_->disconnect(this);
        if (process_->state() != QProcess::NotRunning) {
            killProcessGroup();
            process_->kill();
            process_->waitForFinished(250);
        }
        process_.reset();
    }
    releaseProcessGroup();

    const bool cancelled = cancelRequested_;
    auto doneCb = std::move(onDone_);
    auto cleanCb = std::move(onCleanedUp_);
    onDone_ = nullptr;
    onCleanedUp_ = nullptr;
    stdoutBuf_.clear();
    stdoutOverflow_ = false;
    cancelRequested_ = false;
    state_ = State::Idle;

    if (!cancelled && doneCb) {
        doneCb(response);
    }
    if (cleanCb) {
        cleanCb();
    }
}

void ZincBackend::terminateProcessGroup() {
#if defined(Q_OS_WIN)
    if (jobHandle_) {
        TerminateJobObject(jobHandle_, 1);
    }
#else
    if (pgid_ > 0) {
        ::killpg(pgid_, SIGTERM);
    }
#endif
}

void ZincBackend::killProcessGroup() {
#if defined(Q_OS_WIN)
    if (jobHandle_) {
        TerminateJobObject(jobHandle_, 1);
    }
#else
    if (pgid_ > 0) {
        ::killpg(pgid_, SIGKILL);
    }
#endif
}

void ZincBackend::releaseProcessGroup() {
#if defined(Q_OS_WIN)
    if (jobHandle_) {
        CloseHandle(jobHandle_);
        jobHandle_ = nullptr;
    }
#else
    pgid_ = 0;
#endif
}

} // namespace zinc::mcp
