#pragma once

#include <QObject>

#if !defined(Q_OS_WIN)
#include <signal.h>
#endif

class QSocketNotifier;

namespace zinc::mcp {

class SignalWatcher final : public QObject {
    Q_OBJECT

public:
    explicit SignalWatcher(QObject* parent = nullptr);
    ~SignalWatcher() override;

    SignalWatcher(const SignalWatcher&) = delete;
    SignalWatcher& operator=(const SignalWatcher&) = delete;

    bool install();

signals:
    void signalReceived(int sig);

private:
    void onReadyRead();
    void uninstall();

#if !defined(Q_OS_WIN)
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

} // namespace zinc::mcp
