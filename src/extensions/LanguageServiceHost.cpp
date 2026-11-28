#include "extensions/LanguageServiceHost.hpp"

#include <QCoreApplication>
#include <QPointer>

#include <algorithm>

namespace zinc::extensions {

LanguageServiceHost::LanguageServiceHost(ServiceLaunch launch, ServiceTimings timings, QObject* parent)
    : QObject(parent), launch_(std::move(launch)), timings_(timings) {
    clock_.start();
    helloTimer_ = new QTimer(this);
    helloTimer_->setSingleShot(true);
    connect(helloTimer_, &QTimer::timeout, this, [this] {
        if (state_ == State::Starting) {
            crash(QStringLiteral("the service did not send hello within %1 ms").arg(timings_.helloMs));
        }
    });
    idleTimer_ = new QTimer(this);
    idleTimer_->setSingleShot(true);
    connect(idleTimer_, &QTimer::timeout, this, [this] {
        if (state_ != State::Running) {
            return;
        }
        if (!pending_.empty()) {
            armIdle();  // busy: not idle
            return;
        }
        shutdown();
    });
}

LanguageServiceHost::~LanguageServiceHost() {
    for (auto it = stopping_.begin(); it != stopping_.end(); ++it) {
        teardownNow(it->process, it->group);
    }
    stopping_.clear();
    QProcess* process = process_;
    process_ = nullptr;
    pending_.clear();  // no callbacks: their owners may be gone
    if (process) {
        if (process->state() == QProcess::Running) {
            process->write(encodeFrame(serializeServiceShutdown()));
            process->waitForBytesWritten(200);
            process->waitForFinished(std::min(timings_.shutdownGraceMs, 1000));
        }
        teardownNow(process, group_);
    }
}

qint64 LanguageServiceHost::processId() const {
    return process_ ? process_->processId() : 0;
}

QString LanguageServiceHost::stderrTail(int maxBytes) const {
    return QString::fromUtf8(stderrData_.right(maxBytes)).trimmed();
}

void LanguageServiceHost::setState(State state) {
    if (state_ != state) {
        state_ = state;
        emit stateChanged();
    }
}

void LanguageServiceHost::armIdle() {
    idleTimer_->start(timings_.idleMs);
}

AssistResult LanguageServiceHost::unavailable(const Pending& p) {
    return AssistResult{p.sourceId, p.priority, {}, std::nullopt, false};
}

void LanguageServiceHost::resetFailure() {
    startTimes_.clear();
    if (state_ == State::Failed) {
        lastError_.clear();
        setState(State::Stopped);
    }
}

bool LanguageServiceHost::start() {
    const qint64 now = clock_.elapsed();
    while (!startTimes_.empty() && now - startTimes_.front() > timings_.restartWindowMs) {
        startTimes_.pop_front();
    }
    if (static_cast<int>(startTimes_.size()) >= timings_.maxStarts) {
        lastError_ = QStringLiteral("the service stopped %1 times in a row; not restarting").arg(timings_.maxStarts);
        setState(State::Failed);
        return false;
    }
    startTimes_.push_back(now);
    ++totalStarts_;
    stdoutData_.clear();
    stderrData_.clear();
    hello_.reset();
    malformedInRow_ = 0;
    knownDocs_.clear();

    process_ = new QProcess;
    ProcessGroup::configure(*process_);
    process_->setProgram(launch_.program);
    process_->setArguments(launch_.arguments);
    process_->setWorkingDirectory(launch_.workingDirectory);
    process_->setProcessEnvironment(launch_.environment);
    process_->setProcessChannelMode(QProcess::SeparateChannels);
    connect(process_, &QProcess::readyReadStandardOutput, this, &LanguageServiceHost::onReadyRead);
    connect(process_, &QProcess::readyReadStandardError, this, [this] {
        stderrData_.append(process_->readAllStandardError());
        if (stderrData_.size() > limits::kMaxServiceStderrBytes) {
            stderrData_.remove(0, stderrData_.size() - limits::kMaxServiceStderrBytes);
        }
    });
    connect(process_, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        onReadyRead();
        if (!process_) {
            return;
        }
        crash(status == QProcess::NormalExit ? QStringLiteral("the service exited with code %1").arg(exitCode)
                                             : QStringLiteral("the service crashed"));
    });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && process_) {
            crash(QStringLiteral("the service failed to start: %1").arg(process_->errorString()));
        }
    });
    setState(State::Starting);
    helloTimer_->start(timings_.helloMs);
    process_->start(QIODevice::ReadWrite);
    if (process_) {
        group_ = ProcessGroup::attach(*process_);
    }
    return process_ != nullptr;
}

void LanguageServiceHost::query(const AssistRequest& request, AssistKind kind, const QString& sourceId,
                                int priority, Done done) {
    Pending pending;
    pending.id = nextId_++;
    pending.doc = serviceDocId(request.ticket.ownerKey, request.ticket.blockId);
    pending.kind = kind;
    pending.request = request;
    pending.sourceId = sourceId;
    pending.priority = priority;
    pending.done = std::move(done);

    if (state_ == State::Failed) {
        pending.done(unavailable(pending));
        return;
    }
    // One query per doc: the newer replaces the older, whose late reply is then ignored.
    for (const Pending& old : pending_) {
        if (old.doc == pending.doc) {
            finish(old.id, unavailable(old));
            break;
        }
    }
    if (static_cast<int>(pending_.size()) >= timings_.maxInFlight) {
        pending.done(unavailable(pending));
        return;
    }
    if (state_ == State::Stopped && !start()) {
        pending.done(unavailable(pending));
        return;
    }
    if (!knownDocs_.contains(pending.doc)) {
        knownDocs_.append(pending.doc);
    }
    const quint64 id = pending.id;
    pending_.push_back(std::move(pending));
    armIdle();
    QTimer::singleShot(timings_.queryMs, this, [this, id] {
        for (const Pending& p : pending_) {
            if (p.id == id) {
                finish(id, unavailable(p));  // a late reply is ignored
                return;
            }
        }
    });
    if (state_ == State::Running) {
        send(pending_.back());
    }
}

void LanguageServiceHost::send(Pending& pending) {
    pending.sent = true;
    if (!hello_ || !hello_->offers(pending.kind)) {
        finish(pending.id, unavailable(pending));
        return;
    }
    const qsizetype maxBytes = std::min<qsizetype>(hello_->maxCodeBytes.value_or(limits::kMaxProviderCodeBytes),
                                                   limits::kMaxProviderCodeBytes);
    if (pending.request.text.toUtf8().size() > maxBytes) {
        finish(pending.id, unavailable(pending));
        return;
    }
    ServiceQuery query;
    query.id = pending.id;
    query.kind = pending.kind;
    query.doc = pending.doc;
    query.fence = fenceOfProviderId(pending.request.providerId);
    query.code = pending.request.text;
    query.cursor = pending.request.cursor;
    process_->write(encodeFrame(serializeServiceQuery(query)));
}

void LanguageServiceHost::flushQueued() {
    // `send` may answer (and remove) entries: walk by id.
    QList<quint64> ids;
    for (const Pending& p : pending_) {
        if (!p.sent) {
            ids.append(p.id);
        }
    }
    for (const quint64 id : std::as_const(ids)) {
        for (Pending& p : pending_) {
            if (p.id == id && !p.sent) {
                send(p);
                break;
            }
        }
    }
}

void LanguageServiceHost::finish(quint64 id, AssistResult result) {
    for (auto it = pending_.begin(); it != pending_.end(); ++it) {
        if (it->id == id) {
            Done done = std::move(it->done);
            pending_.erase(it);
            if (done) {
                done(std::move(result));
            }
            return;
        }
    }
}

void LanguageServiceHost::resolveAllUnavailable() {
    std::deque<Pending> all = std::move(pending_);
    pending_.clear();
    QPointer<LanguageServiceHost> self(this);
    for (Pending& p : all) {
        if (p.done) {
            p.done(unavailable(p));
        }
        if (!self) {
            return;
        }
    }
}

void LanguageServiceHost::closeDoc(const QString& doc) {
    if (!knownDocs_.removeOne(doc)) {
        return;
    }
    for (const Pending& p : pending_) {
        if (p.doc == doc) {
            finish(p.id, unavailable(p));
            break;
        }
    }
    if (state_ == State::Running && process_) {
        process_->write(encodeFrame(serializeServiceClose(doc)));
    }
}

void LanguageServiceHost::onReadyRead() {
    if (!process_) {
        return;
    }
    stdoutData_.append(process_->readAllStandardOutput());
    for (;;) {
        if (!process_) {
            return;
        }
        const FrameRead frame = decodeFrame(stdoutData_, limits::kMaxServiceFrameBytes);
        if (frame.status == FrameStatus::Incomplete) {
            return;
        }
        if (frame.status == FrameStatus::TooLarge) {
            crash(QStringLiteral("the service sent a frame over the size limit"));
            return;
        }
        stdoutData_.remove(0, frame.consumed);
        handleFrame(frame.payload);
    }
}

void LanguageServiceHost::handleFrame(const QByteArray& payload) {
    if (isNotJsonObject(payload)) {
        crash(QStringLiteral("the service sent a frame that is not a JSON object"));
        return;
    }
    if (state_ == State::Starting) {
        handleHello(payload);
        return;
    }
    handleReply(payload);
}

void LanguageServiceHost::handleHello(const QByteArray& payload) {
    auto hello = parseServiceHello(payload, launch_.serviceId);
    if (hello.is_err()) {
        crash(hello.unwrap_err().message);
        return;
    }
    helloTimer_->stop();
    hello_ = std::move(hello).unwrap();
    setState(State::Running);
    armIdle();
    flushQueued();
}

void LanguageServiceHost::noteMalformed(std::optional<quint64> id, const QString& why) {
    ++malformedInRow_;
    if (id) {
        for (const Pending& p : pending_) {
            if (p.id == *id) {
                finish(*id, unavailable(p));
                break;
            }
        }
    }
    if (malformedInRow_ >= limits::kServiceMaxMalformedInRow) {
        crash(QStringLiteral("%1 malformed replies in a row (last: %2)")
                  .arg(malformedInRow_)
                  .arg(why));
    }
}

void LanguageServiceHost::handleReply(const QByteArray& payload) {
    if (serviceFrameOp(payload) == QLatin1String("hello")) {
        crash(QStringLiteral("the service sent a second hello"));
        return;
    }
    auto reply = parseServiceReply(payload);
    if (reply.is_err()) {
        noteMalformed(serviceFrameId(payload), reply.unwrap_err().message);
        return;
    }
    const ReplAssistReply value = std::move(reply).unwrap();
    const Pending* found = nullptr;
    for (const Pending& p : pending_) {
        if (p.id == value.wire.id) {
            found = &p;
            break;
        }
    }
    if (!found) {
        return;  // late reply to a dropped or answered query: ignored, not an error
    }
    const Pending pending = *found;  // `finish` removes it
    if (value.kind != pending.kind) {
        noteMalformed(pending.id, QStringLiteral("reply kind does not match the query"));
        return;
    }
    if (value.error) {
        malformedInRow_ = 0;  // a well-formed refusal
        finish(pending.id, unavailable(pending));
        return;
    }
    const auto result = assistResultFromWire(value.wire, pending.kind, pending.request, pending.sourceId,
                                             pending.priority);
    if (!result) {
        noteMalformed(pending.id, QStringLiteral("invalid items or range"));
        return;
    }
    malformedInRow_ = 0;
    finish(pending.id, *result);
}

void LanguageServiceHost::crash(const QString& why) {
    if (!process_) {
        return;
    }
    const QString tail = stderrTail(512);
    lastError_ = tail.isEmpty() ? why : why + QStringLiteral(": ") + tail;
    releaseProcess(false);
    // The restart policy: a service that keeps stopping is failed until the user acts.
    const qint64 now = clock_.elapsed();
    while (!startTimes_.empty() && now - startTimes_.front() > timings_.restartWindowMs) {
        startTimes_.pop_front();
    }
    setState(static_cast<int>(startTimes_.size()) >= timings_.maxStarts ? State::Failed : State::Stopped);
    resolveAllUnavailable();
}

void LanguageServiceHost::shutdown() {
    if (!process_) {
        return;
    }
    releaseProcess(true);
    setState(State::Stopped);
    resolveAllUnavailable();
}

void LanguageServiceHost::releaseProcess(bool graceful) {
    QProcess* process = process_;
    const ProcessGroup group = std::move(group_);
    process_ = nullptr;
    group_ = ProcessGroup();
    helloTimer_->stop();
    idleTimer_->stop();
    stdoutData_.clear();
    hello_.reset();
    knownDocs_.clear();
    QObject::disconnect(process, nullptr, this, nullptr);
    if (graceful && process->state() == QProcess::Running) {
        process->write(encodeFrame(serializeServiceShutdown()));
        const quint64 id = nextStop_++;
        stopping_.insert(id, Stopping{process, group});
        connect(process, &QProcess::finished, this, [this, id] { finishStop(id); });
        QTimer::singleShot(timings_.shutdownGraceMs, this, [this, id] { finishStop(id); });
        return;
    }
    teardownAsync(process, group, timings_.shutdownGraceMs);
}

void LanguageServiceHost::finishStop(quint64 stopId) {
    const auto it = stopping_.find(stopId);
    if (it == stopping_.end()) {
        return;
    }
    const Stopping stop = *it;
    stopping_.erase(it);
    QObject::disconnect(stop.process, nullptr, this, nullptr);
    teardownAsync(stop.process, stop.group, timings_.shutdownGraceMs);
}

}  // namespace zinc::extensions
