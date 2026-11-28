#pragma once

// One language service process (docs/language-service-protocol.md): started lazily on the first
// query, kept while it is used, stopped after an idle period, restarted after a crash a limited
// number of times, and asked to shut down gracefully before its process group is terminated.
//
// Queries are asynchronous. `done` of a query is called exactly once, on the caller's thread, with
// an available result when the service answered with a valid reply and an unavailable one in every
// other case (replaced by a newer query of the same doc, over the in-flight limit, unanswered for
// the query timeout, the service ended or failed). A late reply to a query that was already
// answered or dropped is ignored. Replies are validated against the request's snapshot
// (assistResultFromWire); malformed ones are dropped, and too many in a row end the process.

#include "extensions/EditorAssist.hpp"
#include "extensions/LanguageServiceProtocol.hpp"
#include "extensions/LanguageServices.hpp"
#include "extensions/ProcessGroup.hpp"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>

#include <deque>
#include <functional>
#include <memory>

namespace zinc::extensions {

struct ServiceLaunch {
    QString program;
    QStringList arguments;
    QString workingDirectory;
    QProcessEnvironment environment;
    QString serviceId;  // the manifest ID the hello must name
};

struct ServiceTimings {
    int helloMs = limits::kServiceHelloTimeoutMs;
    int idleMs = limits::kServiceIdleTimeoutMs;
    int queryMs = limits::kServiceQueryTimeoutMs;
    int shutdownGraceMs = limits::kServiceShutdownGraceMs;
    int restartWindowMs = limits::kServiceRestartWindowMs;
    int maxStarts = limits::kServiceMaxStarts;
    int maxInFlight = limits::kServiceMaxInFlight;
};

class LanguageServiceHost : public QObject {
    Q_OBJECT
public:
    enum class State { Stopped, Starting, Running, Failed };

    LanguageServiceHost(ServiceLaunch launch, ServiceTimings timings, QObject* parent = nullptr);
    ~LanguageServiceHost() override;

    using Done = std::function<void(AssistResult)>;

    State state() const { return state_; }
    bool isAlive() const { return state_ == State::Starting || state_ == State::Running; }
    qint64 processId() const;
    QString lastError() const { return lastError_; }
    // The end of the service's stderr (at most `maxBytes`).
    QString stderrTail(int maxBytes = 4096) const;
    int startCount() const { return totalStarts_; }
    int pendingCount() const { return static_cast<int>(pending_.size()); }
    int malformedInRow() const { return malformedInRow_; }

    // Starts the process when it is not running (unless failed), then sends the query.
    void query(const AssistRequest& request, AssistKind kind, const QString& sourceId, int priority, Done done);
    // Tells the service the cell is gone (when it is running and knows the doc).
    void closeDoc(const QString& doc);
    // Graceful stop: shutdown frame, then the process group is terminated after the grace period.
    // Idempotent. The service restarts lazily on the next query.
    void shutdown();
    // Clears the failed state and the start history (package re-enabled or retried by the user).
    void resetFailure();

signals:
    void stateChanged();

private:
    struct Pending {
        quint64 id = 0;
        QString doc;
        AssistKind kind = AssistKind::Complete;
        AssistRequest request;
        QString sourceId;
        int priority = 0;
        Done done;
        bool sent = false;
    };
    struct Stopping {
        QProcess* process = nullptr;
        ProcessGroup group;
    };

    bool start();
    void onReadyRead();
    void handleFrame(const QByteArray& payload);
    void handleHello(const QByteArray& payload);
    void handleReply(const QByteArray& payload);
    void flushQueued();
    void send(Pending& pending);
    void finish(quint64 id, AssistResult result);
    void resolveAllUnavailable();
    void noteMalformed(std::optional<quint64> id, const QString& why);
    // The process ended or misbehaved: stop it hard, remember why, apply the restart policy.
    void crash(const QString& why);
    // Common to crash and shutdown: detaches the process and answers every pending query.
    void releaseProcess(bool graceful);
    void finishStop(quint64 stopId);
    void setState(State state);
    void armIdle();
    static AssistResult unavailable(const Pending& p);

    ServiceLaunch launch_;
    ServiceTimings timings_;
    State state_ = State::Stopped;
    QProcess* process_ = nullptr;
    ProcessGroup group_;
    QByteArray stdoutData_;
    QByteArray stderrData_;
    std::optional<ServiceHello> hello_;
    QString lastError_;
    quint64 nextId_ = 1;
    std::deque<Pending> pending_;
    int malformedInRow_ = 0;
    int totalStarts_ = 0;
    std::deque<qint64> startTimes_;  // ms since steady epoch, within the restart window
    QElapsedTimer clock_;
    QTimer* helloTimer_ = nullptr;
    QTimer* idleTimer_ = nullptr;
    QHash<quint64, Stopping> stopping_;
    quint64 nextStop_ = 1;
    QStringList knownDocs_;  // docs queried in this process's lifetime
};

}  // namespace zinc::extensions
