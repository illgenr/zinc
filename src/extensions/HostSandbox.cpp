#include "extensions/HostSandbox.hpp"

#include <QtGlobal>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif
#if defined(Q_OS_LINUX)
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <cerrno>
#endif

namespace zinc::extensions {

namespace {

#if defined(Q_OS_WIN)
int dupFd(int fd) { return _dup(fd); }
int dup2Fd(int from, int to) { return _dup2(from, to); }
void closeFd(int fd) { _close(fd); }
std::FILE* openFd(int fd, const char* mode) { return _fdopen(fd, mode); }
#else
int dupFd(int fd) {
    // Close-on-exec so no child could inherit the channel.
    return fcntl(fd, F_DUPFD_CLOEXEC, 3);
}
int dup2Fd(int from, int to) { return dup2(from, to); }
void closeFd(int fd) { ::close(fd); }
std::FILE* openFd(int fd, const char* mode) { return fdopen(fd, mode); }
#endif

void makeBlocking(int fd) {
#if !defined(Q_OS_WIN)
    const int flags = fcntl(fd, F_GETFL);
    if (flags >= 0 && (flags & O_NONBLOCK) != 0) {
        fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
    }
#else
    Q_UNUSED(fd);
#endif
}

}  // namespace

FrameChannels isolateStdio() {
    FrameChannels fallback;
    fallback.in = stdin;
    fallback.out = stdout;
    fallback.inFd = 0;
    fallback.outFd = 1;

    std::fflush(stdout);
    const int inFd = dupFd(0);
    const int outFd = dupFd(1);
    if (inFd < 0 || outFd < 0) {
        if (inFd >= 0) closeFd(inFd);
        if (outFd >= 0) closeFd(outFd);
        return fallback;
    }
#if defined(Q_OS_WIN)
    const char* nullDevice = "NUL";
    _setmode(inFd, _O_BINARY);
    _setmode(outFd, _O_BINARY);
#else
    const char* nullDevice = "/dev/null";
#endif
    makeBlocking(inFd);
    makeBlocking(outFd);

    std::FILE* in = openFd(inFd, "rb");
    std::FILE* out = openFd(outFd, "wb");
    if (!in || !out) {
        return fallback;
    }
    // fd 0 -> null device, fd 1 -> stderr. Writes through the C library's stdout also land
    // on stderr, which the app drains and caps.
#if defined(Q_OS_WIN)
    const int nullFd = _open(nullDevice, _O_RDONLY);
#else
    const int nullFd = open(nullDevice, O_RDONLY);
#endif
    if (nullFd >= 0) {
        dup2Fd(nullFd, 0);
        if (nullFd != 0) closeFd(nullFd);
    }
    dup2Fd(2, 1);
#if defined(Q_OS_WIN)
    // The CRT descriptors are not what child processes inherit: Windows hands them the OS standard
    // handles. Repoint those too (a `shell-command` child must not write into the frame pipe or read
    // the request pipe), and keep the private frame handles out of every child.
    SetStdHandle(STD_INPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(0)));
    SetStdHandle(STD_OUTPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(1)));
    SetHandleInformation(reinterpret_cast<HANDLE>(_get_osfhandle(inFd)), HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(reinterpret_cast<HANDLE>(_get_osfhandle(outFd)), HANDLE_FLAG_INHERIT, 0);
#endif
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    FrameChannels channels;
    channels.in = in;
    channels.out = out;
    channels.inFd = inFd;
    channels.outFd = outFd;
    return channels;
}

bool sandboxDisabledByEnvironment() {
    const char* env = std::getenv("ZINC_EXTENSION_NO_SANDBOX");
    return env && *env && std::strcmp(env, "0") != 0;
}

LandlockMasks landlockMasksForAbi(int abi) {
    LandlockMasks m;
    if (abi < 1) return m;
    m.fs = (1ULL << 13) - 1;  // EXECUTE .. MAKE_SYM (ABI 1)
    m.attrSize = 8;
    if (abi >= 2) m.fs |= 1ULL << 13;  // REFER
    if (abi >= 3) m.fs |= 1ULL << 14;  // TRUNCATE
    if (abi >= 4) {
        m.net = 0x3;  // BIND_TCP | CONNECT_TCP
        m.attrSize = 16;
    }
    if (abi >= 5) m.fs |= 1ULL << 15;  // IOCTL_DEV
    if (abi >= 6) {
        m.scoped = 0x3;  // ABSTRACT_UNIX_SOCKET | SIGNAL
        m.attrSize = 24;
    }
    return m;
}

#if defined(Q_OS_LINUX)
namespace {

// Syscall numbers 444 to 446 are the same on every architecture; used when the libc headers
// predate them. The attribute struct is declared here so older <linux/landlock.h> is enough.
#ifndef __NR_landlock_create_ruleset
#define __NR_landlock_create_ruleset 444
#endif
#ifndef __NR_landlock_restrict_self
#define __NR_landlock_restrict_self 446
#endif
constexpr unsigned long kCreateRulesetVersion = 1UL << 0;  // LANDLOCK_CREATE_RULESET_VERSION

struct RulesetAttr {
    std::uint64_t handledAccessFs;
    std::uint64_t handledAccessNet;
    std::uint64_t scoped;
};

}  // namespace
#endif

SandboxResult applyOsSandbox() {
    SandboxResult result;
    if (sandboxDisabledByEnvironment()) {
        result.detail = QStringLiteral("disabled by ZINC_EXTENSION_NO_SANDBOX");
        return result;
    }
#if defined(Q_OS_LINUX)
    const long abiRaw = syscall(__NR_landlock_create_ruleset, nullptr, 0, kCreateRulesetVersion);
    if (abiRaw < 1) {
        result.detail = QStringLiteral("Landlock unavailable (errno %1)").arg(errno);
        return result;
    }
    result.abi = static_cast<int>(abiRaw);
    const LandlockMasks masks = landlockMasksForAbi(result.abi);
    RulesetAttr attr{masks.fs, masks.net, masks.scoped};
    const int ruleset = static_cast<int>(syscall(__NR_landlock_create_ruleset, &attr, masks.attrSize, 0UL));
    if (ruleset < 0) {
        result.detail = QStringLiteral("landlock_create_ruleset failed (errno %1)").arg(errno);
        return result;
    }
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
        const int err = errno;
        ::close(ruleset);
        result.detail = QStringLiteral("PR_SET_NO_NEW_PRIVS failed (errno %1)").arg(err);
        return result;
    }
    const long rc = syscall(__NR_landlock_restrict_self, ruleset, 0UL);
    const int err = errno;
    ::close(ruleset);
    if (rc != 0) {
        result.detail = QStringLiteral("landlock_restrict_self failed (errno %1)").arg(err);
        return result;
    }
    result.applied = true;
    result.detail = QStringLiteral("Landlock ABI %1: all filesystem%2%3 access denied")
                        .arg(result.abi)
                        .arg(masks.net ? QStringLiteral(", TCP") : QString())
                        .arg(masks.scoped ? QStringLiteral(", abstract sockets, signals") : QString());
    return result;
#else
    result.detail = QStringLiteral("no OS sandbox implemented on this platform");
    return result;
#endif
}

long long memoryLimitMb() {
    long long limitMb = 1024;
    if (const char* env = std::getenv("ZINC_EXTENSION_MEMORY_MB")) {
        limitMb = std::max(64LL, std::atoll(env));
    }
    return limitMb;
}

unsigned long long heapCeilingBytes(long long limitMb) {
    const unsigned long long half =
        static_cast<unsigned long long>(std::max(limitMb, 64LL)) * 1024ULL * 1024ULL / 2ULL;
    return std::max(half, 32ULL * 1024ULL * 1024ULL);
}

}  // namespace zinc::extensions
