#include "extensions/SchemeReplSession.hpp"

#include "extensions/ExtensionHostClient.hpp"

#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include "extensions/ProcessGroup.hpp"

namespace zinc::extensions {

namespace {

ReplReply errorReply(quint64 id, const QString& code, const QString& message) {
    ReplReply reply;
    reply.id = id;
    reply.error = ExtensionError{code, message, {}, 0};
    return reply;
}

}  // namespace

QString replPhaseName(ReplPhase phase) {
    switch (phase) {
    case ReplPhase::Startup: return QStringLiteral("startup");
    case ReplPhase::Init: return QStringLiteral("init");
    case ReplPhase::Evaluation: return QStringLiteral("evaluation");
    case ReplPhase::None: break;
    }
    return {};
}

SchemeReplSession::SchemeReplSession(QObject* parent)
    : QObject(parent), helperProgram_(ExtensionHostClient::defaultHelperProgram()) {
    assistTimer_ = new QTimer(this);
    assistTimer_->setSingleShot(true);
    connect(assistTimer_, &QTimer::timeout, this, [this] {
        abandonAssist(codes::kTimeout, QStringLiteral("the assist query timed out"));
    });
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, [this] {
        switch (phase_) {
        case ReplPhase::Startup:
            endSession(codes::kTimeout,
                       adapter_ ? withDiagnostics(QStringLiteral("the adapter did not send its hello in time"))
                                : QStringLiteral("Scheme helper did not become ready in time"));
            break;
        case ReplPhase::Init:
            endSession(codes::kTimeout, QStringLiteral("the init file did not finish in time"));
            break;
        default:
            endSession(codes::kTimeout, adapter_ ? withDiagnostics(QStringLiteral("evaluation did not finish in time"))
                                                 : QStringLiteral("evaluation did not finish in time"));
            break;
        }
    });
}

SchemeReplSession::~SchemeReplSession() {
    // No callbacks: their owners may already be gone.
    pending_ = nullptr;
    assistDone_ = nullptr;
    QProcess* process = process_;
    process_ = nullptr;
    teardownNow(process, group_);
}

void SchemeReplSession::completeLater(OutcomeCompletion done, ReplReply reply) {
    QTimer::singleShot(0, this, [done = std::move(done), reply = std::move(reply)] {
        if (done) {
            ReplOutcome outcome;
            outcome.reply = reply;
            done(outcome);
        }
    });
}

bool SchemeReplSession::startHelper() {
    process_ = new QProcess(this);
    stdoutData_.clear();
    stderrData_.clear();
    initReply_.reset();

    hello_.reset();
    apiAdvertised_ = false;
    apiPending_ = false;
    lastApiId_ = 0;
    assistOps_.clear();
    abandonedAssists_.clear();
    ++generation_;
    ProcessGroup::configure(*process_);
    if (adapter_) {
        process_->setProgram(adapter_->program);
        process_->setArguments(adapter_->arguments);
        process_->setWorkingDirectory(adapter_->workingDirectory);
    } else {
        process_->setProgram(helperProgram_);
        process_->setArguments({QStringLiteral("--repl")});
        process_->setWorkingDirectory(QDir::tempPath());
    }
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
                   withDiagnostics(status == QProcess::NormalExit
                                       ? QStringLiteral("%1 exited with code %2").arg(subject()).arg(exitCode)
                                       : QStringLiteral("%1 crashed").arg(subject())));
    });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            endSession(codes::kHelperNotFound,
                       adapter_ ? QStringLiteral("adapter failed to start: %1").arg(process_->errorString())
                                : QStringLiteral("Scheme helper failed to start"));
        }
    });
    phase_ = ReplPhase::Startup;
    timer_->start(startupTimeoutMs_);
    process_->start(QIODevice::ReadWrite);
    if (process_) {
        group_ = ProcessGroup::attach(*process_);
    }
    return process_ != nullptr;
}

void SchemeReplSession::evaluate(const QString& source, int timeoutMs, Completion done) {
    evaluateDetailed(source, timeoutMs, [done = std::move(done)](const ReplOutcome& outcome) {
        if (done) {
            done(outcome.reply);
        }
    });
}

void SchemeReplSession::evaluateDetailed(const QString& source, int timeoutMs,
                                         OutcomeCompletion done) {
    const quint64 id = nextId_++;
    if (pending_) {
        completeLater(std::move(done),
                      errorReply(id, codes::kBusy, QStringLiteral("an evaluation is running")));
        return;
    }
    // A Run has priority over a query in flight: drop the query, ignore its late reply.
    abandonAssist(codes::kCancelled, QStringLiteral("an evaluation started"));
    const int effectiveTimeout = timeoutMs <= limits::kUnlimitedTimeoutMs
                                     ? limits::kUnlimitedTimeoutMs
                                     : std::clamp(timeoutMs, 1, limits::kMaxTimeoutMs);
    const ReplRequest request{id, source, effectiveTimeout};
    const QByteArray payload = adapter_ ? serializeProviderEval(ProviderEval{id, source})
                                        : serializeReplRequest(request);
    pendingCodeBytes_ = source.toUtf8().size();
    if (pendingCodeBytes_ > limits::kMaxReplSourceBytes
        || payload.size() > limits::kMaxReplRequestFrameBytes) {
        completeLater(std::move(done), errorReply(id, codes::kRequestTooLarge,
                                                  QStringLiteral("input exceeds the size limit")));
        return;
    }
    const QString program = adapter_ ? adapter_->program : helperProgram_;
    if (!process_ && !QFileInfo(program).isExecutable()) {
        completeLater(std::move(done),
                      errorReply(id, codes::kHelperNotFound,
                                 adapter_ ? QStringLiteral("adapter not found: %1").arg(program)
                                          : QStringLiteral("Scheme helper not found: %1").arg(helperProgram_)));
        return;
    }

    pending_ = std::move(done);
    pendingId_ = id;
    pendingEval_ = payload;
    pendingTimeoutMs_ = effectiveTimeout;
    if (process_) {
        dispatchEval();  // a started helper that is idle has already been through ready and init
        return;
    }
    startHelper();  // failing to start already completed the evaluation
}

void SchemeReplSession::onReady() {
    if (initPath_.isEmpty()) {
        dispatchEval();
        return;
    }
    initId_ = nextId_++;
    phase_ = ReplPhase::Init;
    timer_->start(initTimeoutMs_);
    process_->write(encodeFrame(serializeReplInitRequest(ReplInitRequest{initId_, initPath_})));
}

void SchemeReplSession::dispatchEval() {
    if (adapter_ && hello_ && hello_->maxCodeBytes && pendingCodeBytes_ > *hello_->maxCodeBytes) {
        // Too long for this adapter: the cell is told, the session (and its definitions) stays.
        timer_->stop();
        phase_ = ReplPhase::None;
        OutcomeCompletion done = std::move(pending_);
        pending_ = nullptr;
        pendingEval_.clear();
        QPointer<SchemeReplSession> self(this);
        ReplOutcome outcome;
        outcome.reply = errorReply(pendingId_, codes::kRequestTooLarge,
                                   QStringLiteral("input exceeds the adapter's limit of %1 bytes")
                                       .arg(*hello_->maxCodeBytes));
        if (done) {
            done(outcome);
        }
        return;
    }
    phase_ = ReplPhase::Evaluation;
    if (pendingTimeoutMs_ == limits::kUnlimitedTimeoutMs) {
        timer_->stop();
    } else {
        timer_->start(pendingTimeoutMs_ + killGraceMs_);
    }
    process_->write(encodeFrame(pendingEval_));
}

void SchemeReplSession::onReadyRead() {
    if (!process_) {
        return;
    }
    stdoutData_.append(process_->readAllStandardOutput());
    for (;;) {
        const FrameRead frame = decodeFrame(
            stdoutData_, adapter_ ? limits::kMaxProviderFrameBytes
                                  : (apiAdvertised_ ? limits::kMaxReplApiFrameBytes
                                                    : limits::kMaxReplReplyFrameBytes));
        if (frame.status == FrameStatus::TooLarge) {
            endSession(codes::kResponseTooLarge,
                       QStringLiteral("%1 reply exceeds the size limit").arg(subject()));
            return;
        }
        if (frame.status != FrameStatus::Complete) {
            return;
        }
        stdoutData_.remove(0, frame.consumed);
        if (adapter_) {
            if (!onAdapterFrame(frame.payload)) {
                return;  // the session ended or the next evaluation owns the buffer now
            }
            continue;
        }
        if (const auto control = parseHelperControlFrame(frame.payload)) {
            if (control->kind == HelperControlKind::Ready && phase_ == ReplPhase::Startup) {
                assistOps_ = control->assist;
                apiAdvertised_ = control->api >= 1;
                onReady();
            }
            continue;
        }
        if (apiAdvertised_) {
            if (isReplApiRequest(frame.payload)) {
                onApiRequest(frame.payload);
                if (!process_) {
                    return;
                }
                continue;
            }
            if (frame.payload.size() > limits::kMaxReplReplyFrameBytes) {
                endSession(codes::kResponseTooLarge, QStringLiteral("Scheme helper reply exceeds the size limit"));
                return;
            }
        }
        if ((assistDone_ || !abandonedAssists_.isEmpty()) && onAssistFrame(frame.payload)) {
            if (!process_) {
                return;
            }
            continue;
        }
        if (phase_ == ReplPhase::Startup) {
            // Not ready: the helper reports why it could not start as an error response.
            const RunOutcome failed = parseResponse(frame.payload, {});
            endSession(failed.error ? failed.error->code : codes::kProtocolError,
                       failed.error ? failed.error->message
                                    : QStringLiteral("Scheme helper sent a reply nobody asked for"));
            return;
        }
        if (phase_ == ReplPhase::Init) {
            auto parsed = parseReplInitReply(frame.payload);
            if (parsed.is_err()) {
                const ExtensionError error = parsed.unwrap_err();
                endSession(error.code, error.message);
                return;
            }
            ReplInitReply init = std::move(parsed).unwrap();
            if (init.id != initId_) {
                endSession(codes::kProtocolError,
                           QStringLiteral("Scheme helper sent a reply nobody asked for"));
                return;
            }
            // A helper without init support (Biwa) answers "unsupported": nothing to show.
            if (!(init.error && init.error->code == codes::kUnsupported)) {
                initReply_ = std::move(init);
            }
            dispatchEval();
            continue;
        }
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
        dropApiCall();
        timer_->stop();
        phase_ = ReplPhase::None;  // idle until the next evaluation
        OutcomeCompletion done = std::move(pending_);
        pending_ = nullptr;
        ReplOutcome outcome;
        outcome.reply = std::move(reply);
        outcome.init = std::move(initReply_);
        initReply_.reset();
        const bool moreBuffered = !stdoutData_.isEmpty();        QPointer<SchemeReplSession> self(this);
        done(outcome);
        // `done` may have destroyed or stopped this session, or started the next evaluation,
        // whose reply cannot be in this buffer yet. Frames the helper sent after the reply (an
        // apiRequest made while idle) may already be buffered, though, when both arrived in one
        // read (usual with Windows pipes): handle them on the next turn, as a later read would.
        if (moreBuffered && self) {
            QTimer::singleShot(0, self, [self] {
                if (self && self->process_ && !self->stdoutData_.isEmpty()) {
                    self->onReadyRead();
                }
            });
        }
        return;
    }
}

QString SchemeReplSession::subject() const {
    return adapter_ ? QStringLiteral("adapter") : QStringLiteral("Scheme helper");
}

// The message plus the tail of the adapter's stderr, which usually says why it died.
QString SchemeReplSession::withDiagnostics(const QString& message) const {
    const QString diag = QString::fromUtf8(stderrData_).trimmed();
    if (diag.isEmpty()) {
        return message;
    }
    constexpr qsizetype kTail = 2048;
    return message + QStringLiteral("\n") + (diag.size() > kTail ? QStringLiteral("...") + diag.right(kTail) : diag);
}

// One frame from an adapter. Returns false when the caller must stop reading (session ended,
// or a completion ran that may have started the next evaluation).
bool SchemeReplSession::onAdapterFrame(const QByteArray& payload) {
    if (phase_ == ReplPhase::Startup) {
        auto parsed = parseProviderHello(payload, adapter_->providerId);
        if (parsed.is_err()) {
            const ExtensionError error = parsed.unwrap_err();
            endSession(error.code, withDiagnostics(error.message));
            return false;
        }
        hello_ = std::move(parsed).unwrap();
        assistOps_.clear();
        for (const QString& op : hello_->operations) {
            if (op == kAssistOpComplete || op == kAssistOpHover) {
                assistOps_.append(op);
            }
        }
        onReady();
        return true;
    }
    if ((assistDone_ || !abandonedAssists_.isEmpty()) && onAssistFrame(payload)) {
        return process_ != nullptr;
    }
    auto parsed = parseProviderResult(payload);
    if (parsed.is_err()) {
        const ExtensionError error = parsed.unwrap_err();
        endSession(error.code, withDiagnostics(error.message));
        return false;
    }
    ReplReply reply = std::move(parsed).unwrap();
    if (!pending_ || reply.id != pendingId_) {
        endSession(codes::kProtocolError, withDiagnostics(QStringLiteral("adapter sent a result nobody asked for")));
        return false;
    }
    timer_->stop();
    phase_ = ReplPhase::None;
    OutcomeCompletion done = std::move(pending_);
    pending_ = nullptr;
    ReplOutcome outcome;
    outcome.reply = std::move(reply);
    done(outcome);
    return false;
}

// An apiRequest frame. The answer is written later (next event-loop turn at the earliest), and
// only while this exact call is still wanted.
void SchemeReplSession::onApiRequest(const QByteArray& payload) {
    auto parsed = parseReplApiRequest(payload);
    if (parsed.is_err()) {
        const ExtensionError e = parsed.unwrap_err();
        endSession(e.code, e.message);
        return;
    }
    const ReplApiRequest request = std::move(parsed).unwrap();
    if (request.apiId <= lastApiId_) {
        endSession(codes::kProtocolError,
                   QStringLiteral("Scheme helper reused an application API call ID"));
        return;
    }
    lastApiId_ = request.apiId;
    const auto refuse = [this, &request](const QString& code, const QString& message) {
        ApiAnswer answer;
        answer.error = QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}};
        sendApiReply(request.apiId, answer);
    };
    if (apiPending_) {
        refuse(QStringLiteral("document-busy"),  // i18n-ignore: protocol text
               QStringLiteral("Another application call from this evaluation is still running"));
        return;
    }
    if (!pending_ || phase_ != ReplPhase::Evaluation) {
        refuse(QStringLiteral("permission-denied"),  // i18n-ignore: protocol text
               QStringLiteral("The application API is only available while a cell is evaluating"));
        return;
    }
    if (!apiHandler_) {
        refuse(QStringLiteral("permission-denied"),  // i18n-ignore: protocol text
               QStringLiteral("The application API is not enabled for this session"));
        return;
    }
    apiPending_ = true;
    apiPendingId_ = request.apiId;
    apiCancelled_ = std::make_shared<bool>(false);
    const quint64 generation = generation_;
    const quint64 evalId = pendingId_;
    const std::shared_ptr<bool> cancelled = apiCancelled_;
    QPointer<SchemeReplSession> self(this);
    QTimer::singleShot(0, this, [self, request, generation, evalId, cancelled] {
        if (!self || *cancelled || !self->apiPending_ || self->apiPendingId_ != request.apiId
            || self->generation_ != generation) {
            return;
        }
        ApiCall call;
        call.apiId = request.apiId;
        call.method = request.method;
        call.params = request.params;
        call.generation = generation;
        call.evalId = evalId;
        call.cancelled = [cancelled] { return *cancelled; };
        const quint64 apiId = request.apiId;
        self->apiHandler_(call, [self, apiId, cancelled](const ApiAnswer& answer) {
            if (!self || *cancelled || !self->apiPending_ || self->apiPendingId_ != apiId) {
                return;  // Stop, timeout or a newer helper: nobody waits for this answer
            }
            self->apiPending_ = false;
            self->sendApiReply(apiId, answer);
        });
    });
}

void SchemeReplSession::sendApiReply(quint64 apiId, const ApiAnswer& answer) {
    if (!process_) {
        return;
    }
    ReplApiReply reply{apiId, answer.ok, answer.result, answer.error};
    QByteArray payload = serializeReplApiReply(reply);
    if (payload.size() > limits::kMaxReplApiFrameBytes) {
        reply.ok = false;
        reply.result = {};
        reply.error = QJsonObject{{QStringLiteral("code"), QStringLiteral("limit-exceeded")},  // i18n-ignore: protocol text
                                  {QStringLiteral("message"), QStringLiteral("The reply is larger than the frame limit")}};
        payload = serializeReplApiReply(reply);
    }
    process_->write(encodeFrame(payload));
}

void SchemeReplSession::dropApiCall() {
    if (apiCancelled_) {
        *apiCancelled_ = true;
    }
    apiCancelled_.reset();
    apiPending_ = false;
}

void SchemeReplSession::endSession(const QString& code, const QString& message) {
    if (!process_) {
        return;
    }
    dropApiCall();
    apiAdvertised_ = false;
    QProcess* process = process_;
    const ReplPhase lost = phase_;
    assistOps_.clear();
    abandonedAssists_.clear();
    process_ = nullptr;
    phase_ = ReplPhase::None;
    timer_->stop();
    stdoutData_.clear();
    const ProcessGroup group = std::move(group_);
    group_ = ProcessGroup();
    teardownAsync(process, group, terminateGraceMs_);  // disconnects: late replies are dropped

    {
        // The query in flight dies with the process.
        const AssistCompletion assistDone = std::move(assistDone_);
        assistDone_ = nullptr;
        assistTimer_->stop();
        if (assistDone) {
            ReplAssistReply reply;
            reply.kind = assistKind_;
            reply.wire.id = assistId_;
            reply.error = ExtensionError{codes::kCancelled, QStringLiteral("the session ended"), {}, 0};
            assistDone(reply);
        }
    }
    OutcomeCompletion done = std::move(pending_);
    pending_ = nullptr;
    pendingEval_.clear();
    initReply_.reset();
    QPointer<SchemeReplSession> self(this);
    if (done) {
        ReplOutcome outcome;
        outcome.reply = errorReply(pendingId_, code, message);
        outcome.lostPhase = lost;
        done(outcome);
    }
    if (self) {
        emit ended(code, lost);
    }
}

void SchemeReplSession::stop() {
    endSession(codes::kCancelled, QStringLiteral("evaluation was stopped"));
}

bool SchemeReplSession::canAssist(AssistKind kind) const {
    return process_ && phase_ == ReplPhase::None && !pending_
           && assistOps_.contains(assistOpName(kind));
}

bool SchemeReplSession::assist(AssistKind kind, const QString& source, int cursor,
                               AssistCompletion done) {
    if (!canAssist(kind) || !done || cursor < 0 || cursor > source.size()) {
        return false;
    }
    const qsizetype bytes = source.toUtf8().size();
    if (bytes > limits::kMaxReplSourceBytes
        || (adapter_ && hello_ && hello_->maxCodeBytes && bytes > *hello_->maxCodeBytes)) {
        return false;
    }
    abandonAssist(codes::kCancelled, QStringLiteral("a newer query replaced it"));
    const quint64 id = nextId_++;
    const ReplAssistRequest request{id, kind, source, cursor};
    assistId_ = id;
    assistKind_ = kind;
    assistDone_ = std::move(done);
    assistTimer_->start(assistTimeoutMs_);
    process_->write(encodeFrame(adapter_ ? serializeProviderAssist(request)
                                         : serializeReplAssistRequest(request)));
    return true;
}

// Completes the query in flight with `code` and remembers that its reply may still come.
void SchemeReplSession::abandonAssist(const QString& code, const QString& message) {
    if (!assistDone_) {
        return;
    }
    assistTimer_->stop();
    abandonedAssists_.insert(assistId_);
    const AssistCompletion done = std::move(assistDone_);
    assistDone_ = nullptr;
    ReplAssistReply reply;
    reply.kind = assistKind_;
    reply.wire.id = assistId_;
    reply.error = ExtensionError{code, message, {}, 0};
    QPointer<SchemeReplSession> self(this);
    done(reply);
    Q_UNUSED(self);
}

void SchemeReplSession::completeAssist(const ReplAssistReply& reply) {
    assistTimer_->stop();
    const AssistCompletion done = std::move(assistDone_);
    assistDone_ = nullptr;
    if (done) {
        done(reply);
    }
}

bool SchemeReplSession::onAssistFrame(const QByteArray& payload) {
    const QString op = adapter_ ? providerFrameOp(payload) : QString();
    if (adapter_ ? (op != QLatin1String("completions") && op != kAssistOpHover)
                 : (payload.indexOf("\"op\":\"complete\"") < 0
                    && payload.indexOf("\"op\":\"hover\"") < 0)) {
        return false;
    }
    auto parsed = adapter_ ? parseProviderAssistReply(payload) : parseReplAssistReply(payload);
    if (parsed.is_err()) {
        // A broken assist reply costs the answer, not the session. Its id is unknown, so the
        // query in flight (if any) is the one that failed.
        if (assistDone_) {
            ReplAssistReply failed;
            failed.kind = assistKind_;
            failed.wire.id = assistId_;
            failed.error = parsed.unwrap_err();
            completeAssist(failed);
        }
        return true;
    }
    const ReplAssistReply reply = std::move(parsed).unwrap();
    if (abandonedAssists_.remove(reply.wire.id)) {
        return true;  // the answer to a query nobody waits for any more
    }
    if (!assistDone_ || reply.wire.id != assistId_ || reply.kind != assistKind_) {
        endSession(codes::kProtocolError, withDiagnostics(QStringLiteral("%1 sent an assist reply nobody asked for").arg(subject())));
        return true;
    }
    completeAssist(reply);
    return true;
}

}  // namespace zinc::extensions
