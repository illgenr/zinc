#pragma once

#include <QObject>
#include <QString>

#ifdef Q_OS_UNIX
#include <signal.h>
#endif

class QSocketNotifier;

namespace zinc::daemon {

/**
 * SignalWatcher - Async-signal-safe bridge delivering SIGTERM/SIGINT into the Qt event loop.
 */
class SignalWatcher : public QObject {
    Q_OBJECT

public:
    explicit SignalWatcher(QObject* parent = nullptr);
    ~SignalWatcher() override;

    SignalWatcher(const SignalWatcher&) = delete;
    SignalWatcher& operator=(const SignalWatcher&) = delete;

    bool install(QString* error = nullptr);
    [[nodiscard]] bool isInstalled() const { return installed_; }

signals:
    void signalReceived(int sig);

private:
    void onReadyRead();
    void uninstall();

#ifdef Q_OS_UNIX
    static void handleSignal(int sig);

    int fds_[2]{-1, -1};
    struct sigaction prevSigTerm_{};
    struct sigaction prevSigInt_{};
    bool hasPrevSigTerm_ = false;
    bool hasPrevSigInt_ = false;
#endif
    QSocketNotifier* notifier_ = nullptr;
    bool installed_ = false;
};

} // namespace zinc::daemon
