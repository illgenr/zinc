#pragma once

// App-side end of one Scheme REPL session: a long-lived `zinc-extension-host --repl` process
// (plan/scheme-repl.md, ReplProtocol.hpp).
//
// The helper starts on the first evaluate(). One evaluation runs at a time; another one while
// it runs completes with kBusy. A timeout (the helper's or the app's backstop), stop(), a
// crash, or a malformed or oversized reply ends the session: the helper is killed, the pending
// evaluation completes with that error, and ended() is emitted. Definitions are then gone; the
// next evaluate() starts a fresh helper. Completions run on this object's thread, exactly once
// per evaluate(), and never after the session is destroyed.
//
// Phases and deadlines (each with its own parent-side watchdog; the helper's own eval timeout
// stays the primary one):
//   Startup     helper started, waiting for its "ready" frame      startupTimeoutMs (10 s)
//   Init        init request sent (only when an init path is set), initTimeoutMs (120 s)
//               waiting for the init reply
//   Evaluation  eval request sent                                  timeoutMs + killGraceMs;
//                                                                  none when timeoutMs is 0
// The first evaluate() runs Startup, then Init, then Evaluation; later ones only Evaluation.
// An init error does not stop the evaluation: the source is still evaluated and the init
// reply is delivered with the outcome. stop(), a watchdog, a crash or a protocol error in any
// phase ends the session, and the outcome names the phase that was lost.
//
// Every helper runs in its own process group / job (ProcessGroup.hpp); ending a session
// terminates the whole group without blocking: SIGTERM, then SIGKILL after terminateGraceMs.

#include "extensions/ProcessGroup.hpp"
#include "extensions/ReplProtocol.hpp"

#include <QByteArray>
#include <QObject>
#include <QString>

#include <algorithm>
#include <functional>
#include <optional>

class QProcess;
class QTimer;

namespace zinc::extensions {

// Where a session was when it ended.
enum class ReplPhase { None, Startup, Init, Evaluation };
QString replPhaseName(ReplPhase phase);  // "startup", "init", "evaluation", "" for None

// What an evaluation delivers: the reply, the init reply when this evaluation started the
// helper and ran the init file, and the phase lost when the session ended before a reply.
struct ReplOutcome {
    ReplReply reply;
    std::optional<ReplInitReply> init;
    ReplPhase lostPhase = ReplPhase::None;  // set iff the session ended (reply.error is set)
};

class SchemeReplSession : public QObject {
    Q_OBJECT

public:
    using Completion = std::function<void(const ReplReply&)>;
    using OutcomeCompletion = std::function<void(const ReplOutcome&)>;

    explicit SchemeReplSession(QObject* parent = nullptr);
    ~SchemeReplSession() override;

    void setHelperProgram(const QString& program) { helperProgram_ = program; }
    QString helperProgram() const { return helperProgram_; }
    // Grace period past the evaluation's own timeout before the helper is killed.
    void setKillGraceMs(int ms) { killGraceMs_ = std::max(0, ms); }
    // Absolute init file to load once per helper start, before the first evaluation (Gambit
    // helper); empty: none. Takes effect at the next helper start.
    void setInitPath(const QString& path) { initPath_ = path; }
    QString initPath() const { return initPath_; }
    void setStartupTimeoutMs(int ms) { startupTimeoutMs_ = std::max(1, ms); }
    void setInitTimeoutMs(int ms) { initTimeoutMs_ = std::max(1, ms); }
    // Time between SIGTERM and SIGKILL of the helper's group when a session ends.
    void setTerminateGraceMs(int ms) { terminateGraceMs_ = std::max(0, ms); }

    ReplPhase phase() const { return phase_; }

    bool isStarted() const { return process_ != nullptr; }
    bool isBusy() const { return static_cast<bool>(pending_); }

    // timeoutMs 0 (limits::kUnlimitedTimeoutMs) is unlimited: no helper and no parent deadline.
    void evaluate(const QString& source, int timeoutMs, Completion done);
    void evaluateDetailed(const QString& source, int timeoutMs, OutcomeCompletion done);
    // Ends the session; a running evaluation completes with kCancelled. No-op when not started.
    void stop();

    // Capped helper stderr since the session started; diagnostics only.
    QString diagnostics() const { return QString::fromUtf8(stderrData_); }

signals:
    // The helper is gone and its definitions with it. `code` is kTimeout, kCancelled,
    // kHelperFailed, kProtocolError, kMalformedResult or kResponseTooLarge.
    // `phase` is where it was lost.
    void ended(const QString& code, ReplPhase phase);

private:
    bool startHelper();
    void onReadyRead();
    void onReady();
    void dispatchEval();
    void endSession(const QString& code, const QString& message);
    void completeLater(OutcomeCompletion done, ReplReply reply);

    QString helperProgram_;
    int killGraceMs_ = 1000;
    int terminateGraceMs_ = 1000;
    int startupTimeoutMs_ = 10000;
    int initTimeoutMs_ = 120000;
    QString initPath_;
    ReplPhase phase_ = ReplPhase::None;
    QProcess* process_ = nullptr;
    ProcessGroup group_;
    QTimer* timer_ = nullptr;
    QByteArray stdoutData_;
    QByteArray stderrData_;
    quint64 nextId_ = 1;
    quint64 pendingId_ = 0;
    OutcomeCompletion pending_;
    QByteArray pendingEval_;   // eval frame payload, sent once ready (and init) are done
    int pendingTimeoutMs_ = 0;
    std::optional<ReplInitReply> initReply_;
    quint64 initId_ = 0;
};

}  // namespace zinc::extensions
