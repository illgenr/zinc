#include "mcp/StdioTransport.hpp"

#include "mcp/McpProtocol.hpp"

#include <QMetaObject>

#include <cerrno>
#include <cstdio>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace zinc::mcp {

StdioTransport::StdioTransport(QObject* parent) : QObject(parent) {
#if !defined(Q_OS_WIN)
    if (::pipe(wakePipe_) == 0) {
        for (int fd : wakePipe_) {
            const int flags = ::fcntl(fd, F_GETFD);
            if (flags != -1) {
                ::fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
            }
            const int status = ::fcntl(fd, F_GETFL);
            if (status != -1) {
                ::fcntl(fd, F_SETFL, status | O_NONBLOCK);
            }
        }
    }
#endif
}

StdioTransport::~StdioTransport() {
    stop();
#if !defined(Q_OS_WIN)
    if (wakePipe_[0] >= 0) {
        ::close(wakePipe_[0]);
        wakePipe_[0] = -1;
    }
    if (wakePipe_[1] >= 0) {
        ::close(wakePipe_[1]);
        wakePipe_[1] = -1;
    }
#endif
}

void StdioTransport::start() {
    if (readerThread_.joinable()) {
        return;
    }
    stopRequested_.store(false);
    readerThread_ = std::thread([this] { readerLoop(); });
}

void StdioTransport::stop() {
    stopRequested_.store(true);
#if !defined(Q_OS_WIN)
    if (wakePipe_[1] >= 0) {
        const char byte = 1;
        while (::write(wakePipe_[1], &byte, 1) == -1 && errno == EINTR) {}
    }
#endif
    if (readerThread_.joinable()) {
        readerThread_.join();
    }
}

bool StdioTransport::writeLine(const QByteArray& bytes) {
    if (bytes.isEmpty()) {
        return true;
    }
    const char* ptr = bytes.constData();
    qsizetype remaining = bytes.size();
    while (remaining > 0) {
        const size_t written = std::fwrite(ptr, 1, static_cast<size_t>(remaining), stdout);
        if (written == 0) {
            if (errno == EINTR) {
                std::clearerr(stdout);
                continue;
            }
            return false;
        }
        ptr += written;
        remaining -= static_cast<qsizetype>(written);
    }
    if (std::fflush(stdout) != 0) {
        return false;
    }
    return true;
}

void StdioTransport::readerLoop() {
    QByteArray lineBuf;
    bool oversized = false;
    char buf[8192];

    auto emitCompletedLine = [&] {
        if (oversized) {
            oversized = false;
            lineBuf.clear();
            QMetaObject::invokeMethod(this, [this] { emit oversizedLineReceived(); }, Qt::QueuedConnection);
            return;
        }
        if (lineBuf.endsWith('\r')) {
            lineBuf.chop(1);
        }
        const QByteArray payload = lineBuf;
        lineBuf.clear();
        QMetaObject::invokeMethod(this, [this, payload] { emit lineReceived(payload); }, Qt::QueuedConnection);
    };

    auto processChunk = [&](const char* data, qsizetype len) {
        for (qsizetype i = 0; i < len; ++i) {
            const char ch = data[i];
            if (ch == '\n') {
                emitCompletedLine();
                continue;
            }
            if (oversized) {
                continue;
            }
            if (lineBuf.size() >= kMaxInboundMessageBytes) {
                lineBuf.clear();
                oversized = true;
                continue;
            }
            lineBuf.append(ch);
        }
    };

#if defined(Q_OS_WIN)
    const HANDLE hStdin = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stdin)));
    for (;;) {
        if (stopRequested_.load()) {
            return;
        }
        if (hStdin != INVALID_HANDLE_VALUE && GetFileType(hStdin) == FILE_TYPE_PIPE) {
            DWORD avail = 0;
            if (!PeekNamedPipe(hStdin, nullptr, 0, nullptr, &avail, nullptr)) {
                break;
            }
            if (avail == 0) {
                Sleep(5);
                continue;
            }
        }
        const int n = _read(_fileno(stdin), buf, sizeof(buf));
        if (n > 0) {
            processChunk(buf, n);
            continue;
        }
        if (n == 0) {
            break;
        }
        if (errno == EINTR) {
            continue;
        }
        break;
    }
#else
    for (;;) {
        if (stopRequested_.load()) {
            return;
        }
        pollfd fds[2]{
            {STDIN_FILENO, POLLIN, 0},
            {wakePipe_[0], POLLIN, 0},
        };
        const int nfds = wakePipe_[0] >= 0 ? 2 : 1;
        const int rc = ::poll(fds, static_cast<nfds_t>(nfds), -1);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (nfds == 2 && (fds[1].revents & (POLLIN | POLLERR | POLLHUP)) != 0) {
            return;
        }
        if ((fds[0].revents & (POLLIN | POLLERR | POLLHUP)) != 0) {
            const ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
            if (n > 0) {
                processChunk(buf, static_cast<qsizetype>(n));
                continue;
            }
            if (n == 0) {
                break;
            }
            if (errno == EINTR) {
                continue;
            }
            break;
        }
    }
#endif

    if (!stopRequested_.load()) {
        if (oversized) {
            QMetaObject::invokeMethod(this, [this] { emit oversizedLineReceived(); }, Qt::QueuedConnection);
        } else if (!lineBuf.isEmpty()) {
            emitCompletedLine();
        }
        QMetaObject::invokeMethod(this, [this] { emit eofReceived(); }, Qt::QueuedConnection);
    }
}

} // namespace zinc::mcp
