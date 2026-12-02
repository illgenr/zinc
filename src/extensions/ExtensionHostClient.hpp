#pragma once

// App-side runner for extension commands: one zinc-extension-host process per invocation.
//
// Each run sends one request frame, waits for the helper to exit, and accepts exactly one
// well-formed response frame. Timeouts, crashes, oversized or malformed output and
// cancellation all end in an error outcome with no result, so callers apply zero effects.
//
// Deadlines, each its own parent-side watchdog: Startup (until the helper's "ready" frame,
// startupTimeoutMs, 10 s), then, when RunRequest::initPath is set, Init (until the "initDone"
// frame, initTimeoutMs, 120 s), then the command (request.timeoutMs + killGraceMs, which
// starts only after init, so a slow successful init never eats the command's time). Set
// initPath only for the Gambit helper: the Biwa helper sends no initDone frame. A timeout
// error says which phase it was in. Every helper runs in its own process group / job
// (ProcessGroup.hpp), ended without blocking when the run finishes, however it finishes:
// SIGTERM, then SIGKILL after terminateGraceMs, so children outliving the helper die too.
// The completion callback runs exactly once on this object's thread (with kCancelled when
// cancel() ends the run), and never after the client is destroyed.

#include "extensions/ExtensionProtocol.hpp"
#include "extensions/ExtensionRuntime.hpp"
#include "extensions/ReplProtocol.hpp"

#include <QHash>
#include <QObject>
#include <QString>

#include <functional>
#include <memory>

class QProcess;
class QTimer;

namespace zinc::extensions {

class ExtensionHostClient : public QObject {
    Q_OBJECT

public:
    using Completion = std::function<void(const RunOutcome&)>;

    explicit ExtensionHostClient(QObject* parent = nullptr);
    ~ExtensionHostClient() override;

    // The helper beside the running executable (inside the bundle's MacOS folder on macOS),
    // or ZINC_EXTENSION_HOST when set.
    static QString defaultHelperProgram(SchemeRuntimeKind kind = SchemeRuntimeKind::Biwa);

    void setHelperProgram(const QString& program) { helperProgram_ = program; }
    QString helperProgram() const { return helperProgram_; }

    void setMaxConcurrent(int count) { maxConcurrent_ = std::max(1, count); }
    int maxConcurrent() const { return maxConcurrent_; }

    // Grace period past the request's own timeout before the helper is killed.
    void setKillGraceMs(int ms) { killGraceMs_ = std::max(0, ms); }
    void setStartupTimeoutMs(int ms) { startupTimeoutMs_ = std::max(1, ms); }
    void setInitTimeoutMs(int ms) { initTimeoutMs_ = std::max(1, ms); }
    void setTerminateGraceMs(int ms) { terminateGraceMs_ = std::max(0, ms); }

    // Starts a run; returns its ID. Rejections (busy, too large) still complete through
    // `done`, asynchronously. When `apiHandler` is set, application API requests from the helper
    // are dispatched through it on this object's thread; without one, API calls are answered
    // permission-denied.
    quint64 run(const RunRequest& request, Completion done, ApiHandler apiHandler = {});

    // Kills the run and reports kCancelled to its callback. Unknown IDs are ignored.
    void cancel(quint64 id);
    // Cancels every run of a package (used when it is disabled or removed).
    void cancelPackage(const QString& packageId);
    void cancelAll();

    int activeCount() const { return static_cast<int>(runs_.size()); }
    bool isActive(quint64 id) const { return runs_.contains(id); }

private:
    struct Run;

    void finishRun(quint64 id, RunOutcome outcome);
    void completeLater(Completion done, RunOutcome outcome);
    void onReadyRead(quint64 id);
    void onApiRequest(quint64 id, const QByteArray& payload);
    void sendApiReply(quint64 id, quint64 apiId, const ApiAnswer& answer);
    void onFinished(quint64 id);
    void onTimeout(quint64 id);

    QString helperProgram_;
    int maxConcurrent_ = 2;
    int killGraceMs_ = 1000;
    int terminateGraceMs_ = 1000;
    int startupTimeoutMs_ = 10000;
    int initTimeoutMs_ = 120000;
    quint64 nextId_ = 1;
    QHash<quint64, std::shared_ptr<Run>> runs_;
};

}  // namespace zinc::extensions
