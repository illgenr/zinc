#include "extensions/SchemeReplSession.hpp"

#include "extensions/ExtensionHostClient.hpp"

#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QTimer>

namespace zinc::extensions {

namespace {

ReplReply errorReply(quint64 id, const QString& code, const QString& message) {
    ReplReply reply;
    reply.id = id;
    reply.error = ExtensionError{code, message, {}, 0};
    return reply;
}

void killProcess(QProcess* process) {
    if (!process) {
        return;
    }
    process->disconnect();
    if (process->state() != QProcess::NotRunning) {
        process->kill();
        process->waitForFinished(1000);
    }
    process->deleteLater();
}

}  // namespace

SchemeReplSession::SchemeReplSession(QObject* parent)
    : QObject(parent), helperProgram_(ExtensionHostClient::defaultHelperProgram()) {}

SchemeReplSession::~SchemeReplSession() {
    // No callbacks: their owners may already be gone.
    pending_ = nullptr;
    killProcess(process_);
    process_ = nullptr;
}

void SchemeReplSession::completeLater(Completion done, ReplReply reply) {
    QTimer::singleShot(0, this, [done = std::move(done), reply = std::move(reply)] {
        if (done) {
            done(reply);
        }
    });
}

bool SchemeReplSession::startHelper() {
    process_ = new QProcess(this);
    timer_ = new QTimer(process_);
    timer_->setSingleShot(true);
    stdoutData_.clear();
    stderrData_.clear();

    process_->setProgram(helperProgram_);
    process_->setArguments({QStringLiteral("--repl")});
    process_->setWorkingDirectory(QDir::tempPath());
    process_->setProcessChannelMode(QProcess::SeparateChannels);
    connect(process_, &QProcess::readyReadStandardOutput, this, &SchemeReplSession::onReadyRead);
    connect(process_, &QProcess::readyReadStandardError, this, [this] {
        const QByteArray data = process_->readAllStandardError();
        if (stderrData_.size() < limits::kMaxDiagnosticsBytes) {
            stderrData_.append(data.left(limits::kMaxDiagnosticsBytes - stderrData_.size()));
        }
    });
    connect(process_, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        onReadyRead();
        if (!process_) {
            return;  // the last reply already ended the session
        }
        endSession(codes::kHelperFailed,
                   status == QProcess::NormalExit
                       ? QStringLiteral("Scheme helper exited with code %1").arg(exitCode)
                       : QStringLiteral("Scheme helper crashed"));
    });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            endSession(codes::kHelperNotFound, QStringLiteral("Scheme helper failed to start"));
        }
    });
    connect(timer_, &QTimer::timeout, this, [this] {
        endSession(codes::kTimeout, QStringLiteral("evaluation did not finish in time"));
    });
    process_->start(QIODevice::ReadWrite);
    return process_ != nullptr;
}

void SchemeReplSession::evaluate(const QString& source, int timeoutMs, Completion done) {
    const quint64 id = nextId_++;
    if (pending_) {
        completeLater(std::move(done),
                      errorReply(id, codes::kBusy, QStringLiteral("an evaluation is running")));
        return;
    }
    const ReplRequest request{id, source, std::clamp(timeoutMs, 1, limits::kMaxTimeoutMs)};
    const QByteArray payload = serializeReplRequest(request);
    if (source.toUtf8().size() > limits::kMaxReplSourceBytes
        || payload.size() > limits::kMaxReplRequestFrameBytes) {
        completeLater(std::move(done), errorReply(id, codes::kRequestTooLarge,
                                                  QStringLiteral("input exceeds the size limit")));
        return;
    }
    if (!process_ && !QFileInfo(helperProgram_).isExecutable()) {
        completeLater(std::move(done),
                      errorReply(id, codes::kHelperNotFound,
                                 QStringLiteral("Scheme helper not found: %1").arg(helperProgram_)));
        return;
    }

    pending_ = std::move(done);
    pendingId_ = id;
    if (!process_ && !startHelper()) {
        return;  // failing to start already completed the evaluation
    }
    timer_->start(request.timeoutMs + killGraceMs_);
    process_->write(encodeFrame(payload));
}

void SchemeReplSession::onReadyRead() {
    if (!process_) {
        return;
    }
    stdoutData_.append(process_->readAllStandardOutput());
    for (;;) {
        const FrameRead frame = decodeFrame(stdoutData_, limits::kMaxReplReplyFrameBytes);
        if (frame.status == FrameStatus::TooLarge) {
            endSession(codes::kResponseTooLarge,
                       QStringLiteral("Scheme helper reply exceeds the size limit"));
            return;
        }
        if (frame.status != FrameStatus::Complete) {
            return;
        }
        stdoutData_.remove(0, frame.consumed);
        auto parsed = parseReplReply(frame.payload);
        if (parsed.is_err()) {
            const ExtensionError error = parsed.unwrap_err();
            endSession(error.code, error.message);
            return;
        }
        ReplReply reply = std::move(parsed).unwrap();
        if (!pending_ || reply.id != pendingId_) {
            endSession(codes::kProtocolError,
                       QStringLiteral("Scheme helper sent a reply nobody asked for"));
            return;
        }
        if (reply.error && reply.error->code == codes::kTimeout) {
            // The helper exits after a timeout; report its own message.
            endSession(codes::kTimeout, reply.error->message);
            return;
        }
        timer_->stop();
        Completion done = std::move(pending_);
        pending_ = nullptr;
        done(reply);
        // `done` may have destroyed or stopped this session, or started the next evaluation,
        // whose reply cannot be in this buffer yet.
        return;
    }
}

void SchemeReplSession::endSession(const QString& code, const QString& message) {
    if (!process_) {
        return;
    }
    QProcess* process = process_;
    process_ = nullptr;
    timer_ = nullptr;  // owned by the process
    stdoutData_.clear();
    killProcess(process);

    Completion done = std::move(pending_);
    pending_ = nullptr;
    QPointer<SchemeReplSession> self(this);
    if (done) {
        done(errorReply(pendingId_, code, message));
    }
    if (self) {
        emit ended(code);
    }
}

void SchemeReplSession::stop() {
    endSession(codes::kCancelled, QStringLiteral("evaluation was stopped"));
}

}  // namespace zinc::extensions
