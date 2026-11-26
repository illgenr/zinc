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

#include "extensions/ReplProtocol.hpp"

#include <QByteArray>
#include <QObject>
#include <QString>

#include <functional>

class QProcess;
class QTimer;

namespace zinc::extensions {

class SchemeReplSession : public QObject {
    Q_OBJECT

public:
    using Completion = std::function<void(const ReplReply&)>;

    explicit SchemeReplSession(QObject* parent = nullptr);
    ~SchemeReplSession() override;

    void setHelperProgram(const QString& program) { helperProgram_ = program; }
    QString helperProgram() const { return helperProgram_; }
    // Grace period past the evaluation's own timeout before the helper is killed.
    void setKillGraceMs(int ms) { killGraceMs_ = std::max(0, ms); }

    bool isStarted() const { return process_ != nullptr; }
    bool isBusy() const { return static_cast<bool>(pending_); }

    void evaluate(const QString& source, int timeoutMs, Completion done);
    // Ends the session; a running evaluation completes with kCancelled. No-op when not started.
    void stop();

    // Capped helper stderr since the session started; diagnostics only.
    QString diagnostics() const { return QString::fromUtf8(stderrData_); }

signals:
    // The helper is gone and its definitions with it. `code` is kTimeout, kCancelled,
    // kHelperFailed, kProtocolError, kMalformedResult or kResponseTooLarge.
    void ended(const QString& code);

private:
    bool startHelper();
    void onReadyRead();
    void endSession(const QString& code, const QString& message);
    void completeLater(Completion done, ReplReply reply);

    QString helperProgram_;
    int killGraceMs_ = 1000;
    QProcess* process_ = nullptr;
    QTimer* timer_ = nullptr;
    QByteArray stdoutData_;
    QByteArray stderrData_;
    quint64 nextId_ = 1;
    quint64 pendingId_ = 0;
    Completion pending_;
};

}  // namespace zinc::extensions
