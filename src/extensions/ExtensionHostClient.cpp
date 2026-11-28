#include "extensions/ExtensionHostClient.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QTimer>

#include "extensions/ProcessGroup.hpp"

namespace zinc::extensions {

struct ExtensionHostClient::Run {
    QString packageId;
    QStringList granted;
    Completion done;
    QProcess* process = nullptr;
    QTimer* timer = nullptr;
    QByteArray stdoutData;
    QByteArray stderrData;
    bool overflow = false;
    enum class Phase { Startup, Init, Command } phase = Phase::Startup;
    bool expectInit = false;
    int commandTimeoutMs = 0;
    ProcessGroup group;
};

namespace {

void appendCapped(QByteArray& buffer, const QByteArray& data, qsizetype cap) {
    if (buffer.size() < cap) {
        buffer.append(data.left(cap - buffer.size()));
    }
}

}  // namespace

ExtensionHostClient::ExtensionHostClient(QObject* parent)
    : QObject(parent), helperProgram_(defaultHelperProgram()) {}

ExtensionHostClient::~ExtensionHostClient() {
    // Terminate children without invoking callbacks: their owners may already be gone.
    for (const auto& run : std::as_const(runs_)) {
        teardownNow(run->process, run->group);
    }
    runs_.clear();
}

QString ExtensionHostClient::defaultHelperProgram(SchemeRuntimeKind kind) {
    const QString overridePath = qEnvironmentVariable(helperOverrideEnvVar(kind).toLatin1().constData());
    if (!overridePath.isEmpty()) {
        return overridePath;
    }
    return QDir(QCoreApplication::applicationDirPath()).filePath(helperFileName(kind));
}

void ExtensionHostClient::completeLater(Completion done, RunOutcome outcome) {
    QTimer::singleShot(0, this, [done = std::move(done), outcome = std::move(outcome)] {
        if (done) {
            done(outcome);
        }
    });
}

quint64 ExtensionHostClient::run(const RunRequest& request, Completion done) {
    const quint64 id = nextId_++;
    if (activeCount() >= maxConcurrent_) {
        completeLater(std::move(done), failure(codes::kBusy,
                                               QStringLiteral("too many extension commands are running")));
        return id;
    }
    const QByteArray payload = serializeRequest(request);
    if (payload.size() > limits::kMaxRequestFrameBytes) {
        completeLater(std::move(done), failure(codes::kRequestTooLarge,
                                               QStringLiteral("request exceeds the size limit")));
        return id;
    }
    if (!QFileInfo(helperProgram_).isExecutable()) {
        completeLater(std::move(done), failure(codes::kHelperNotFound,
                                               QStringLiteral("extension helper not found: %1")
                                                   .arg(helperProgram_)));
        return id;
    }

    auto run = std::make_shared<Run>();
    run->packageId = request.packageId;
    run->granted = request.capabilities;
    run->done = std::move(done);
    run->process = new QProcess(this);
    run->timer = new QTimer(this);
    run->expectInit = !request.initPath.isEmpty();
    run->commandTimeoutMs = request.timeoutMs;
    runs_.insert(id, run);

    QProcess* process = run->process;
    ProcessGroup::configure(*process);
    process->setProgram(helperProgram_);
    process->setWorkingDirectory(QDir::tempPath());
    process->setProcessChannelMode(QProcess::SeparateChannels);
    connect(process, &QProcess::readyReadStandardOutput, this, [this, id] { onReadyRead(id); });
    connect(process, &QProcess::readyReadStandardError, this, [this, id] {
        if (auto it = runs_.find(id); it != runs_.end()) {
            appendCapped((*it)->stderrData, (*it)->process->readAllStandardError(),
                         limits::kMaxDiagnosticsBytes);
        }
    });
    connect(process, &QProcess::finished, this, [this, id] { onFinished(id); });
    connect(process, &QProcess::errorOccurred, this, [this, id](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            finishRun(id, failure(codes::kHelperNotFound,
                                  QStringLiteral("extension helper failed to start")));
        }
    });

    run->timer->setSingleShot(true);
    connect(run->timer, &QTimer::timeout, this, [this, id] { onTimeout(id); });
    run->timer->start(startupTimeoutMs_);

    process->start(QIODevice::ReadWrite);
    if (!runs_.contains(id)) {
        return id;  // failing to start already finished the run
    }
    run->group = ProcessGroup::attach(*process);
    process->write(encodeFrame(payload));
    process->closeWriteChannel();
    return id;
}

void ExtensionHostClient::onReadyRead(quint64 id) {
    auto it = runs_.find(id);
    if (it == runs_.end()) {
        return;
    }
    Run& run = **it;
    run.stdoutData.append(run.process->readAllStandardOutput());
    // Control frames move the deadline phases along; the response is the first other frame.
    for (;;) {
        const FrameRead lead = decodeFrame(run.stdoutData, limits::kMaxResponseFrameBytes);
        const auto control = lead.status == FrameStatus::Complete
                                 ? parseHelperControlFrame(lead.payload)
                                 : std::nullopt;
        if (!control) {
            break;
        }
        run.stdoutData.remove(0, lead.consumed);
        if (control->kind == HelperControlKind::Ready && run.phase == Run::Phase::Startup) {
            run.phase = run.expectInit ? Run::Phase::Init : Run::Phase::Command;
        } else if (control->kind == HelperControlKind::InitDone && run.phase == Run::Phase::Init) {
            run.phase = Run::Phase::Command;
        } else {
            continue;
        }
        run.timer->start(run.phase == Run::Phase::Init ? initTimeoutMs_
                                                       : run.commandTimeoutMs + killGraceMs_);
    }
    if (run.stdoutData.size() > 4 + limits::kMaxResponseFrameBytes
        || decodeFrame(run.stdoutData, limits::kMaxResponseFrameBytes).status
               == FrameStatus::TooLarge) {
        finishRun(id, failure(codes::kResponseTooLarge,
                              QStringLiteral("helper response exceeds the size limit")));
    }
}

void ExtensionHostClient::onTimeout(quint64 id) {
    const auto it = runs_.find(id);
    if (it == runs_.end()) {
        return;
    }
    switch ((*it)->phase) {
    case Run::Phase::Startup:
        finishRun(id, failure(codes::kTimeout,
                              QStringLiteral("extension helper did not become ready within %1 ms "
                                             "(startup)").arg(startupTimeoutMs_)));
        break;
    case Run::Phase::Init:
        finishRun(id, failure(codes::kTimeout,
                              QStringLiteral("init file did not finish within %1 ms (init)")
                                  .arg(initTimeoutMs_)));
        break;
    case Run::Phase::Command:
        finishRun(id, failure(codes::kTimeout,
                              QStringLiteral("command did not finish within %1 ms")
                                  .arg((*it)->commandTimeoutMs)));
        break;
    }
}

void ExtensionHostClient::onFinished(quint64 id) {
    auto it = runs_.find(id);
    if (it == runs_.end()) {
        return;
    }
    Run& run = **it;
    run.stdoutData.append(run.process->readAllStandardOutput());
    appendCapped(run.stderrData, run.process->readAllStandardError(), limits::kMaxDiagnosticsBytes);

    if (run.process->exitStatus() != QProcess::NormalExit) {
        finishRun(id, failure(codes::kHelperFailed, QStringLiteral("extension helper crashed")));
        return;
    }
    // Skip the helper's control frames ("ready", "initDone") before the response.
    for (;;) {
        const FrameRead lead = decodeFrame(run.stdoutData, limits::kMaxResponseFrameBytes);
        if (lead.status != FrameStatus::Complete || !parseHelperControlFrame(lead.payload)) {
            break;
        }
        run.stdoutData.remove(0, lead.consumed);
    }
    const FrameRead frame = decodeFrame(run.stdoutData, limits::kMaxResponseFrameBytes);
    if (frame.status == FrameStatus::TooLarge) {
        finishRun(id, failure(codes::kResponseTooLarge,
                              QStringLiteral("helper response exceeds the size limit")));
        return;
    }
    if (frame.status != FrameStatus::Complete || frame.consumed != run.stdoutData.size()) {
        finishRun(id, failure(codes::kProtocolError,
                              QStringLiteral("helper exited with code %1 without exactly one "
                                             "response frame")
                                  .arg(run.process->exitCode())));
        return;
    }
    if (run.process->exitCode() != 0) {
        finishRun(id, failure(codes::kHelperFailed,
                              QStringLiteral("extension helper exited with code %1")
                                  .arg(run.process->exitCode())));
        return;
    }
    finishRun(id, parseResponse(frame.payload, run.granted));
}

void ExtensionHostClient::finishRun(quint64 id, RunOutcome outcome) {
    const auto run = runs_.take(id);
    if (!run) {
        return;
    }
    run->timer->stop();
    run->timer->deleteLater();
    outcome.diagnostics = QString::fromUtf8(run->stderrData);
    teardownAsync(run->process, run->group, terminateGraceMs_);
    run->process = nullptr;
    if (run->done) {
        run->done(outcome);
    }
}

void ExtensionHostClient::cancel(quint64 id) {
    finishRun(id, failure(codes::kCancelled, QStringLiteral("command was cancelled")));
}

void ExtensionHostClient::cancelPackage(const QString& packageId) {
    QList<quint64> ids;
    for (auto it = runs_.cbegin(); it != runs_.cend(); ++it) {
        if (it.value()->packageId == packageId) {
            ids.append(it.key());
        }
    }
    for (const quint64 id : std::as_const(ids)) {
        cancel(id);
    }
}

void ExtensionHostClient::cancelAll() {
    const QList<quint64> ids = runs_.keys();
    for (const quint64 id : ids) {
        cancel(id);
    }
}

}  // namespace zinc::extensions
