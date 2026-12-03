#include "daemon/SignalWatcher.hpp"

#include <QSocketNotifier>

#include <cerrno>
#include <csignal>
#include <cstring>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace zinc::daemon {

namespace {

#ifdef Q_OS_UNIX
volatile std::sig_atomic_t s_writeFd = -1;

bool setFdFlags(int fd, QString* error) {
    const int fdFlags = ::fcntl(fd, F_GETFD);
    if (fdFlags == -1 || ::fcntl(fd, F_SETFD, fdFlags | FD_CLOEXEC) == -1) {
        if (error) {
            *error = QStringLiteral("Failed to set FD_CLOEXEC on signal pipe: %1")
                         .arg(QString::fromLocal8Bit(std::strerror(errno)));
        }
        return false;
    }
    const int statusFlags = ::fcntl(fd, F_GETFL);
    if (statusFlags == -1 || ::fcntl(fd, F_SETFL, statusFlags | O_NONBLOCK) == -1) {
        if (error) {
            *error = QStringLiteral("Failed to set O_NONBLOCK on signal pipe: %1")
                         .arg(QString::fromLocal8Bit(std::strerror(errno)));
        }
        return false;
    }
    return true;
}
#endif

} // namespace

SignalWatcher::SignalWatcher(QObject* parent) : QObject(parent) {
    install();
}

SignalWatcher::~SignalWatcher() {
    uninstall();
}

#ifdef Q_OS_UNIX
void SignalWatcher::handleSignal(int sig) {
    const int savedErrno = errno;
    const int fd = static_cast<int>(s_writeFd);
    if (fd >= 0) {
        const unsigned char byte = static_cast<unsigned char>(sig);
        ssize_t written = 0;
        do {
            written = ::write(fd, &byte, 1);
        } while (written == -1 && errno == EINTR);
        (void)written;
    }
    errno = savedErrno;
}
#endif

bool SignalWatcher::install(QString* error) {
    if (installed_) {
        if (error) error->clear();
        return true;
    }
#ifdef Q_OS_UNIX
    if (s_writeFd != -1) {
        if (error) *error = QStringLiteral("Another SignalWatcher is already active");
        return false;
    }
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds_) != 0) {
        if (error) {
            *error = QStringLiteral("Failed to create signal socketpair: %1")
                         .arg(QString::fromLocal8Bit(std::strerror(errno)));
        }
        fds_[0] = -1;
        fds_[1] = -1;
        return false;
    }

    QString flagError;
    if (!setFdFlags(fds_[0], &flagError) || !setFdFlags(fds_[1], &flagError)) {
        ::close(fds_[0]);
        ::close(fds_[1]);
        fds_[0] = -1;
        fds_[1] = -1;
        if (error) *error = flagError;
        return false;
    }

    s_writeFd = fds_[1];

    struct sigaction action {};
    action.sa_handler = &SignalWatcher::handleSignal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;

    if (::sigaction(SIGTERM, &action, &prevSigTerm_) != 0) {
        if (error) {
            *error = QStringLiteral("Failed to install SIGTERM handler: %1")
                         .arg(QString::fromLocal8Bit(std::strerror(errno)));
        }
        uninstall();
        return false;
    }
    hasPrevSigTerm_ = true;

    if (::sigaction(SIGINT, &action, &prevSigInt_) != 0) {
        if (error) {
            *error = QStringLiteral("Failed to install SIGINT handler: %1")
                         .arg(QString::fromLocal8Bit(std::strerror(errno)));
        }
        uninstall();
        return false;
    }
    hasPrevSigInt_ = true;

    notifier_ = new QSocketNotifier(fds_[0], QSocketNotifier::Read, this);
    connect(notifier_, &QSocketNotifier::activated, this, &SignalWatcher::onReadyRead);
    installed_ = true;
    if (error) error->clear();
    return true;
#else
    installed_ = true;
    if (error) error->clear();
    return true;
#endif
}

void SignalWatcher::uninstall() {
#ifdef Q_OS_UNIX
    s_writeFd = -1;
    if (hasPrevSigTerm_) {
        ::sigaction(SIGTERM, &prevSigTerm_, nullptr);
        hasPrevSigTerm_ = false;
    }
    if (hasPrevSigInt_) {
        ::sigaction(SIGINT, &prevSigInt_, nullptr);
        hasPrevSigInt_ = false;
    }
    if (notifier_) {
        notifier_->setEnabled(false);
        delete notifier_;
        notifier_ = nullptr;
    }
    if (fds_[0] >= 0) {
        ::close(fds_[0]);
        fds_[0] = -1;
    }
    if (fds_[1] >= 0) {
        ::close(fds_[1]);
        fds_[1] = -1;
    }
#endif
    installed_ = false;
}

void SignalWatcher::onReadyRead() {
#ifdef Q_OS_UNIX
    if (fds_[0] < 0) {
        return;
    }
    unsigned char buf[64];
    for (;;) {
        const ssize_t n = ::read(fds_[0], buf, sizeof(buf));
        if (n > 0) {
            for (ssize_t i = 0; i < n; ++i) {
                emit signalReceived(static_cast<int>(buf[i]));
            }
            continue;
        }
        if (n == -1 && errno == EINTR) {
            continue;
        }
        break;
    }
#endif
}

} // namespace zinc::daemon
