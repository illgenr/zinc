#pragma once

// App-side runner for extension commands: one zinc-extension-host process per invocation.
//
// Each run sends one request frame, waits for the helper to exit, and accepts exactly one
// well-formed response frame. Timeouts, crashes, oversized or malformed output and
// cancellation all end in an error outcome with no result, so callers apply zero effects.
// The completion callback runs exactly once on this object's thread (with kCancelled when
// cancel() ends the run), and never after the client is destroyed.

#include "extensions/ExtensionProtocol.hpp"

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
    static QString defaultHelperProgram();

    void setHelperProgram(const QString& program) { helperProgram_ = program; }
    QString helperProgram() const { return helperProgram_; }

    void setMaxConcurrent(int count) { maxConcurrent_ = std::max(1, count); }
    int maxConcurrent() const { return maxConcurrent_; }

    // Grace period past the request's own timeout before the helper is killed.
    void setKillGraceMs(int ms) { killGraceMs_ = std::max(0, ms); }

    // Starts a run; returns its ID. Rejections (busy, too large) still complete through
    // `done`, asynchronously.
    quint64 run(const RunRequest& request, Completion done);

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
    void onFinished(quint64 id);

    QString helperProgram_;
    int maxConcurrent_ = 2;
    int killGraceMs_ = 1000;
    quint64 nextId_ = 1;
    QHash<quint64, std::shared_ptr<Run>> runs_;
};

}  // namespace zinc::extensions
