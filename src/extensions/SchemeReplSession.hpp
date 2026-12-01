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
// External providers (docs/repl-provider-protocol.md): setAdapterLaunch() turns the session into
// a client of an adapter process. The lifecycle is the same (one process per cell, started by
// the first evaluate(), phases, watchdogs, process-group teardown, "definitions lost" on any
// end); only the launch (program, arguments, working directory) and the wire format differ: the
// adapter's hello frame plays the part of "ready", there is no init phase, requests are provider
// "eval" frames and replies provider "result" frames (ProviderProtocol.hpp). stdout is frames
// only; stderr is drained, capped at limits::kMaxDiagnosticsBytes, and quoted in the message
// when the adapter dies. The evaluation deadline is the timeoutMs of evaluate().
//
// Editor assistance (EditorAssist.hpp, ReplProtocol.hpp "Assist", docs/repl-provider-protocol.md):
// assist() sends one optional complete or hover query to a session that is started and idle, that
// is, after its first evaluation has finished, and only when the helper or adapter advertised the
// op. It never starts a process and never evaluates anything; it returns false (and does not call
// back) when the session cannot take it. One query is in flight; a newer one replaces it (the old
// one completes with kCancelled). evaluate() cancels the query in flight: the evaluation has
// priority, and the helper's late reply is recognised and dropped. A query that gets no reply in
// assistTimeoutMs completes with kTimeout (the session stays; the reply, if it still comes, is
// dropped). A malformed assist reply completes with an error and does not end the session.
// generation() counts helper starts, so a reply can be tied to the session it was asked of.
//
// Application API calls (ReplProtocol.hpp, "Application API calls"): a helper that advertised
// "api" in its ready frame may send one apiRequest at a time while an evaluation runs. The
// session never interprets it: it checks the frame (one outstanding call, strictly increasing
// apiId, only during an evaluation, only when setApiHandler() installed a handler, else it answers
// permission-denied or document-busy itself), queues the handler for the next event-loop turn (the
// GUI thread is never blocked and no nested event loop runs) and writes the answer back. The
// handler's ApiCall says whether the call is still wanted (`cancelled()`: the session ended, Stop,
// timeout, a newer helper) and an answer given after that is dropped; a handler must check it before
// it has an effect. The origin and the capabilities belong to the handler's owner (the controller
// captures them when Run starts); nothing in the frame can set them.
//
// Every helper runs in its own process group / job (ProcessGroup.hpp); ending a session
// terminates the whole group without blocking: SIGTERM, then SIGKILL after terminateGraceMs.

#include "extensions/ProcessGroup.hpp"
#include "extensions/ProviderProtocol.hpp"
#include "extensions/ReplProtocol.hpp"

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>

class QProcess;
class QTimer;

namespace zinc::extensions {

// Where a session was when it ended.
enum class ReplPhase { None, Startup, Init, Evaluation };
QString replPhaseName(ReplPhase phase);  // "startup", "init", "evaluation", "" for None

// How an external provider's adapter process is started. Never a shell: `program` is run
// directly with `arguments`.
struct AdapterLaunch {
    QString program;
    QStringList arguments;
    QString workingDirectory;
    QString providerId;  // the provider ID its hello must name; empty: not checked
};

// What an evaluation delivers: the reply, the init reply when this evaluation started the
// helper and ran the init file, and the phase lost when the session ended before a reply.
struct ReplOutcome {
    ReplReply reply;
    std::optional<ReplInitReply> init;
    ReplPhase lostPhase = ReplPhase::None;  // set iff the session ended (reply.error is set)
};

// One application API call made by a helper (see the session comment).
struct ApiCall {
    quint64 apiId = 0;
    QString method;
    QJsonObject params;
    quint64 generation = 0;        // the helper start that made it (SchemeReplSession::generation())
    quint64 evalId = 0;            // the evaluation it was made in
    std::function<bool()> cancelled;  // true once the answer would be dropped
};

struct ApiAnswer {
    bool ok = false;
    QJsonObject result;  // ok
    QJsonObject error;   // !ok: {code, message, details?}
};

using ApiCompletion = std::function<void(const ApiAnswer&)>;
// Runs on the session's thread, for one call at a time. Answers (once) now or later.
using ApiHandler = std::function<void(const ApiCall&, ApiCompletion)>;

class SchemeReplSession : public QObject {
    Q_OBJECT

public:
    using Completion = std::function<void(const ReplReply&)>;
    using OutcomeCompletion = std::function<void(const ReplOutcome&)>;

    explicit SchemeReplSession(QObject* parent = nullptr);
    ~SchemeReplSession() override;

    void setHelperProgram(const QString& program) { helperProgram_ = program; }
    QString helperProgram() const { return helperProgram_; }
    // Makes this a session on an external adapter (see above); takes effect at the next start.
    void setAdapterLaunch(const AdapterLaunch& launch) { adapter_ = launch; }
    bool isExternal() const { return adapter_.has_value(); }
    // The adapter's validated hello, once it has sent one.
    std::optional<ProviderHello> adapterHello() const { return hello_; }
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

    // ---- Application API ----
    // Without a handler every call is answered permission-denied. Takes effect immediately.
    void setApiHandler(ApiHandler handler) { apiHandler_ = std::move(handler); }
    // The started helper advertised the application API in its ready frame.
    bool helperHasApi() const { return apiAdvertised_; }
    // The evaluation currently running (its id), 0 when idle.
    quint64 currentEvalId() const { return pending_ ? pendingId_ : 0; }

    // ---- Editor assistance ----
    using AssistCompletion = std::function<void(const ReplAssistReply&)>;
    // The optional ops this session's helper or adapter serves ("complete", "hover"); empty
    // before the session starts and after it ends.
    QStringList assistOps() const { return assistOps_; }
    // Number of helper starts so far (0: never started).
    quint64 generation() const { return generation_; }
    // True when assist() would send `kind` now.
    bool canAssist(AssistKind kind) const;
    bool assist(AssistKind kind, const QString& source, int cursor, AssistCompletion done);
    bool hasAssistInFlight() const { return static_cast<bool>(assistDone_); }
    void setAssistTimeoutMs(int ms) { assistTimeoutMs_ = std::max(1, ms); }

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
    std::optional<AdapterLaunch> adapter_;
    std::optional<ProviderHello> hello_;
    qsizetype pendingCodeBytes_ = 0;
    bool onAdapterFrame(const QByteArray& payload);
    // A frame answering an assist query (current or abandoned). True when `payload` was one.
    bool onAssistFrame(const QByteArray& payload);
    void abandonAssist(const QString& code, const QString& message);
    void completeAssist(const ReplAssistReply& reply);
    void onApiRequest(const QByteArray& payload);
    void sendApiReply(quint64 apiId, const ApiAnswer& answer);
    void dropApiCall();
    ApiHandler apiHandler_;
    bool apiAdvertised_ = false;
    bool apiPending_ = false;
    quint64 apiPendingId_ = 0;
    quint64 lastApiId_ = 0;
    std::shared_ptr<bool> apiCancelled_;
    QStringList assistOps_;
    quint64 generation_ = 0;
    quint64 assistId_ = 0;
    AssistCompletion assistDone_;
    AssistKind assistKind_ = AssistKind::Complete;
    QSet<quint64> abandonedAssists_;  // queries whose late replies must be ignored
    QTimer* assistTimer_ = nullptr;
    int assistTimeoutMs_ = 5000;
    QString withDiagnostics(const QString& message) const;
    QString subject() const;  // "Scheme helper" or "adapter"
};

}  // namespace zinc::extensions
