// zinc-extension-host: runs one extension command and exits, or, with --repl, serves one
// Scheme REPL session.
//
// Default mode reads one request frame from stdin, runs it in a fresh Scheme runtime and writes
// one response frame to stdout (see ExtensionProtocol.hpp). REPL mode keeps one runtime alive
// and answers each eval frame with one reply frame until stdin closes or an evaluation times
// out (see ReplProtocol.hpp). It never opens the profile, a
// workspace or the network; the app sends the extension source and input as data.
// Diagnostics go to stderr, which the app drains and caps separately. Note text is never
// written to stderr.

#include "extensions/ExtensionProtocol.hpp"
#include "extensions/HostSandbox.hpp"
#include "extensions/ReplProtocol.hpp"
#include "extensions/SchemeRuntime.hpp"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QStandardPaths>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif
#if !defined(Q_OS_WIN)
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#if defined(Q_OS_LINUX)
#include <sys/resource.h>
#include <sys/time.h>
#endif

namespace {

using namespace zinc::extensions;

// Address-space cap for the helper (memoryLimitMb(), default 1024). Enforced on Linux only;
// elsewhere the app's timeout and kill are the only limits (see RUNTIME_FINDINGS.md).

// Private frame channels (see HostSandbox.hpp); set once at the top of main().
FrameChannels g_channels;

// Applies the OS sandbox and reports the outcome when ZINC_EXTENSION_HOST_STATS is set.
// The Gambit helper has full access by design (plan/gambit-scheme.md): no Landlock ruleset.
SandboxResult sandboxResult() {
#ifdef ZINC_EXTENSION_HOST_GAMBIT
    return SandboxResult{false, 0, QStringLiteral("full-access runtime")};
#else
    return applyOsSandbox();
#endif
}

void sandboxNow() {
    const SandboxResult result = sandboxResult();
    if (qEnvironmentVariableIsSet("ZINC_EXTENSION_HOST_STATS")) {
        std::fprintf(stderr, "zinc-extension-host: sandbox %s: %s\n",
                     result.applied ? "on" : "off", qPrintable(result.detail));
    }
}

void applyMemoryLimit() {
#if defined(Q_OS_LINUX)
    const long long limitMb = memoryLimitMb();
    const rlim_t bytes = static_cast<rlim_t>(limitMb) * 1024 * 1024;
    rlimit as{bytes, bytes};
    setrlimit(RLIMIT_AS, &as);
#endif
}

void applyResourceLimits(int timeoutMs) {
    applyMemoryLimit();
#if defined(Q_OS_LINUX)
    // CPU time backstop in case the watchdog cannot interrupt (whole seconds, rounded up).
    const rlim_t cpuSeconds = static_cast<rlim_t>(timeoutMs / 1000 + 2);
    rlimit cpu{cpuSeconds, cpuSeconds + 1};
    setrlimit(RLIMIT_CPU, &cpu);
#else
    Q_UNUSED(timeoutMs);
#endif
}

// A REPL session is long-lived, so its CPU backstop is a soft limit moved before each
// evaluation to the CPU time used so far plus the evaluation's timeout; the hard limit stays
// where it was so the soft one can be raised again.
void applyEvaluationCpuLimit(int timeoutMs) {
#if defined(Q_OS_LINUX)
    rusage usage{};
    rlimit cpu{};
    if (getrusage(RUSAGE_SELF, &usage) != 0 || getrlimit(RLIMIT_CPU, &cpu) != 0) {
        return;
    }
    if (timeoutMs <= limits::kUnlimitedTimeoutMs) {
        cpu.rlim_cur = cpu.rlim_max;  // unlimited evaluation: no CPU backstop either
        setrlimit(RLIMIT_CPU, &cpu);
        return;
    }
    const rlim_t used = static_cast<rlim_t>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec + 1);
    const rlim_t soft = used + static_cast<rlim_t>(timeoutMs / 1000 + 2);
    cpu.rlim_cur = cpu.rlim_max == RLIM_INFINITY ? soft : std::min(soft, cpu.rlim_max);
    setrlimit(RLIMIT_CPU, &cpu);
#else
    Q_UNUSED(timeoutMs);
#endif
}

void setBinaryStdio() {
#if defined(Q_OS_WIN)
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
}

// Reads one frame of at most `maxPayloadBytes`. fread returns once it has the bytes asked
// for, so this never waits for more input than the frame holds.
enum class ReadResult { Frame, Eof, Invalid };

ReadResult readExactFrame(QByteArray* payload, qsizetype maxPayloadBytes) {
    unsigned char header[4];
    const size_t got = std::fread(header, 1, sizeof header, g_channels.in);
    if (got == 0) {
        return ReadResult::Eof;
    }
    if (got != sizeof header) {
        return ReadResult::Invalid;
    }
    const qsizetype length = (qsizetype(header[0]) << 24) | (qsizetype(header[1]) << 16)
                             | (qsizetype(header[2]) << 8) | qsizetype(header[3]);
    if (length > maxPayloadBytes) {
        return ReadResult::Invalid;
    }
    payload->resize(length);
    if (length > 0
        && std::fread(payload->data(), 1, static_cast<size_t>(length), g_channels.in)
               != static_cast<size_t>(length)) {
        return ReadResult::Invalid;
    }
    return ReadResult::Frame;
}

int writeResponse(const QByteArray& payload) {
    const QByteArray frame = encodeFrame(payload);
    const size_t written = std::fwrite(frame.constData(), 1, static_cast<size_t>(frame.size()), g_channels.out);
    std::fflush(g_channels.out);
    return written == static_cast<size_t>(frame.size()) ? 0 : 3;
}

// Test hook (--selftest-sandbox): applies the sandbox, then tries to open a file, connect to
// TCP, create a file in the temp dir and read fd 0, and replies with a JSON summary. Used by
// tests/extensions/test_host_sandbox.cpp; never started by the app.
int runSandboxSelfTest() {
    const SandboxResult sandbox = sandboxResult();
    QJsonObject out{{QStringLiteral("applied"), sandbox.applied},
                    {QStringLiteral("abi"), sandbox.abi},
                    {QStringLiteral("detail"), sandbox.detail}};
#if !defined(Q_OS_WIN)
    const int file = ::open("/etc/hostname", O_RDONLY);
    out.insert(QStringLiteral("openAllowed"), file >= 0);
    if (file >= 0) ::close(file);
    const QByteArray tmpPath = (QStandardPaths::writableLocation(QStandardPaths::TempLocation)
                                + QStringLiteral("/zinc-sandbox-selftest-%1").arg(getpid()))
                                   .toUtf8();
    const int created = ::open(tmpPath.constData(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    out.insert(QStringLiteral("createAllowed"), created >= 0);
    if (created >= 0) {
        ::close(created);
        ::unlink(tmpPath.constData());
    }
    const int sock = ::socket(AF_INET, SOCK_STREAM, 0);
    bool connectAllowed = false;
    if (sock >= 0) {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(9);  // discard; a refused connection is not a denial
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        const int rc = ::connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof addr);
        connectAllowed = rc == 0 || errno != EACCES;
        ::close(sock);
    }
    out.insert(QStringLiteral("connectAllowed"), connectAllowed);
    char byte = 0;
    out.insert(QStringLiteral("fd0Eof"), ::read(0, &byte, 1) == 0);
#endif
    return writeResponse(QJsonDocument(out).toJson(QJsonDocument::Compact));
}

// The application API bridge (ReplProtocol.hpp): the runtime sends and reads frames through the
// helper's private channels. The channel is unbuffered on the read side so that a poll on its
// descriptor sees every byte the app wrote; nothing here is reachable from Scheme code except
// through the runtime's own wrappers.
bool apiSend(const QByteArray& payload) {
    return writeResponse(payload) == 0;
}

#if defined(Q_OS_WIN)
// Windows has no poll() for pipes: PeekNamedPipe on the private stdin duplicate reports whether
// bytes (or a closed writer, which the read then turns into EOF) are waiting. Polled every 2 ms.
int apiWait(int timeoutMs) {
    const HANDLE pipe = reinterpret_cast<HANDLE>(_get_osfhandle(g_channels.inFd));
    if (pipe == INVALID_HANDLE_VALUE) {
        return -1;
    }
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeoutMs < 0 ? 0 : timeoutMs);
    for (;;) {
        DWORD available = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) {
            return GetLastError() == ERROR_BROKEN_PIPE ? 1 : -1;  // writer gone: the read sees EOF
        }
        if (available > 0) {
            return 1;
        }
        if (GetTickCount64() >= deadline) {
            return 0;
        }
        Sleep(2);
    }
}
#else
int apiWait(int timeoutMs) {
    pollfd descriptor{g_channels.inFd, POLLIN, 0};
    const int rc = ::poll(&descriptor, 1, timeoutMs);
    if (rc < 0) {
        return errno == EINTR ? 0 : -1;
    }
    if (rc == 0) {
        return 0;
    }
    return (descriptor.revents & (POLLIN | POLLHUP)) != 0 ? 1 : -1;
}
#endif

bool apiReceive(QByteArray* payload) {
    return readExactFrame(payload, limits::kMaxReplApiFrameBytes) == ReadResult::Frame;
}

void installApiHooks() {
    std::setvbuf(g_channels.in, nullptr, _IONBF, 0);
    setHostApiHooks(HostApiHooks{&apiSend, &apiWait, &apiReceive});
}

QByteArray errorResponse(const ExtensionError& error) {
    const QJsonObject reply{
        {QStringLiteral("protocol"), kProtocolVersion},
        {QStringLiteral("ok"), false},
        {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), error.code},
                                              {QStringLiteral("message"), error.message}}},
    };
    return QJsonDocument(reply).toJson(QJsonDocument::Compact);
}

// Serves eval and init frames until stdin closes (exit 0), a frame is unreadable (exit 2) or an
// evaluation times out (its reply is written, then exit 0). The first frame written is the
// ready frame (ExtensionProtocol.hpp), or the runtime's start error instead.
int runRepl() {
    applyMemoryLimit();
    installApiHooks();  // before the runtime is asked what it offers
    SchemeRepl repl;
    sandboxNow();
    if (!repl.isReady()) {
        writeResponse(errorResponse(
            ExtensionError{codes::kRuntimeUnavailable, repl.startError(), {}, 0}));
        return 3;
    }
    if (const int rc = writeResponse(serializeReadyFrame(SchemeRepl::assistOps(), SchemeRepl::applicationApi())); rc != 0) {
        return rc;
    }
    for (;;) {
        QByteArray payload;
        const ReadResult read = readExactFrame(&payload, limits::kMaxReplRequestFrameBytes);
        if (read == ReadResult::Eof) {
            return 0;
        }
        if (read == ReadResult::Invalid) {
            std::fputs("zinc-extension-host: invalid REPL frame on stdin\n", stderr);
            return 2;
        }
        auto parsed = parseReplMessage(payload);
        if (parsed.is_err()) {
            ReplReply reply;
            reply.error = parsed.unwrap_err();
            if (const int rc = writeResponse(serializeReplReply(reply)); rc != 0) {
                return rc;
            }
            continue;
        }
        const ReplMessage message = std::move(parsed).unwrap();
        if (std::holds_alternative<ReplApiReply>(message)) {
            continue;  // an answer to a call nobody waits for any more
        }
        if (const auto* assistRequest = std::get_if<ReplAssistRequest>(&message)) {
            ReplAssistReply reply;
            try {
                reply = repl.assist(*assistRequest);
            } catch (const std::bad_alloc&) {
                reply.kind = assistRequest->kind;
                reply.wire.id = assistRequest->id;
                reply.error = ExtensionError{codes::kSchemeError, QStringLiteral("out of memory"), {}, 0};
            }
            if (const int rc = writeResponse(serializeReplAssistReply(reply)); rc != 0) {
                return rc;
            }
            continue;
        }
        if (const auto* initRequest = std::get_if<ReplInitRequest>(&message)) {
            applyEvaluationCpuLimit(limits::kUnlimitedTimeoutMs);
            SchemeRunStats initStats;
            ReplInitReply reply;
            try {
                reply = repl.init(*initRequest, &initStats);
            } catch (const std::bad_alloc&) {
                reply.id = initRequest->id;
                reply.error = ExtensionError{codes::kInitError,
                                             QStringLiteral("out of memory: the session has ended"),
                                             {}, 0};
                return writeResponse(serializeReplInitReply(reply)) != 0 ? 3 : 0;
            }
            if (const int rc = writeResponse(serializeReplInitReply(reply)); rc != 0) {
                return rc;
            }
            if (repl.isEnded()) {
                return 0;
            }
            continue;
        }
        const ReplRequest request = std::get<ReplRequest>(message);
        applyEvaluationCpuLimit(request.timeoutMs);
        SchemeRunStats stats;
        ReplReply reply;
        try {
            reply = repl.evaluate(request, &stats);
        } catch (const std::bad_alloc&) {
            reply.id = request.id;
            reply.error = ExtensionError{codes::kSchemeError,
                                         QStringLiteral("out of memory: the session has ended"),
                                         {}, 0};
            return writeResponse(serializeReplReply(reply)) != 0 ? 3 : 0;
        }
        if (qEnvironmentVariableIsSet("ZINC_EXTENSION_HOST_STATS")) {
            std::fprintf(stderr, "zinc-extension-host: repl eval %lld ms%s\n",
                         static_cast<long long>(stats.runMs), stats.timedOut ? ", timed out" : "");
        }
        if (const int rc = writeResponse(serializeReplReply(reply)); rc != 0) {
            return rc;
        }
        if (repl.isEnded()) {
            return 0;
        }
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc > 1 && std::strcmp(argv[1], "--version") == 0) {
        std::printf("zinc-extension-host protocol %d api %d\n", kProtocolVersion, kApiVersion);
        return 0;
    }
    setBinaryStdio();
    g_channels = isolateStdio();
    // Test hook: a runtime that writes to the console must not corrupt a frame.
    const bool strayStdout = argc > 1 && std::strcmp(argv[1], "--selftest-stray-stdout") == 0;
    QCoreApplication app(argc, argv);
    // The interpreter core uses functions before their declaration (valid JavaScript); V4
    // warns about each one on stderr.
    QLoggingCategory::setFilterRules(QStringLiteral("qt.qml.usedbeforedeclared=false"));

    if (argc > 1 && std::strcmp(argv[1], "--repl") == 0) {
        return runRepl();
    }
    if (argc > 1 && std::strcmp(argv[1], "--selftest-sandbox") == 0) {
        return runSandboxSelfTest();
    }
    if (strayStdout) {
        std::printf("STRAY printf output\n");
        std::fputs("STRAY fputs output\n", stdout);
#if !defined(Q_OS_WIN)
        if (::write(1, "STRAY write output\n", 19) < 0) {}
#else
        if (_write(1, "STRAY write output\n", 19) < 0) {}
#endif
    }

    // Start the runtime (Gambit has one per process) before the request, so "ready" means it
    // is up. The address-space cap goes on first, as it did when the runtime started later.
    applyMemoryLimit();
    installApiHooks();
    const QString startError = schemeRuntimeStartError();
    QByteArray payload;
    if (!startError.isEmpty()) {
        readExactFrame(&payload, limits::kMaxRequestFrameBytes);  // keep the app's write from hitting a closed pipe
        return writeResponse(
            errorResponse(ExtensionError{codes::kRuntimeUnavailable, startError, {}, 0}));
    }
    if (const int rc = writeResponse(serializeReadyFrame({}, SchemeRepl::applicationApi())); rc != 0) {
        return rc;
    }
    if (readExactFrame(&payload, limits::kMaxRequestFrameBytes) != ReadResult::Frame) {
        std::fputs("zinc-extension-host: no valid request frame on stdin\n", stderr);
        return 2;
    }
    auto parsed = parseRequest(payload);
    if (parsed.is_err()) {
        return writeResponse(errorResponse(parsed.unwrap_err()));
    }
    const RunRequest request = std::move(parsed).unwrap();
#ifdef ZINC_EXTENSION_HOST_GAMBIT
    // The Gambit helper loads the init file first. Init has no deadline, so the CPU backstop
    // is set only afterwards, relative to the CPU time init used.
    const bool withInit = !request.initPath.isEmpty();
#else
    const bool withInit = false;  // the Biwa helper ignores initPath
#endif
    if (withInit) {
        sandboxNow();
        applyEvaluationCpuLimit(limits::kUnlimitedTimeoutMs);
        SchemeRunStats initStats;
        QByteArray initResponse;
        ReplInitReply init;
        try {
            init = runSchemeInit(request.initPath, &initStats);
        } catch (const std::bad_alloc&) {
            init.error = ExtensionError{codes::kInitError, QStringLiteral("out of memory"), {}, 0};
        }
        if (const int rc = writeResponse(serializeInitDoneFrame(init.ok())); rc != 0) {
            return rc;
        }
        if (!init.ok()) {
            QJsonObject error{{QStringLiteral("code"), init.error->code},
                              {QStringLiteral("message"), init.error->message}};
            if (init.error->line > 0) {
                error.insert(QStringLiteral("line"), init.error->line);
            }
            QJsonObject reply{{QStringLiteral("protocol"), kProtocolVersion},
                              {QStringLiteral("ok"), false},
                              {QStringLiteral("error"), error}};
            if (!init.output.isEmpty()) {
                reply.insert(QStringLiteral("log"), init.output.left(limits::kMaxLogBytes / 3));
            }
            return writeResponse(QJsonDocument(reply).toJson(QJsonDocument::Compact));
        }
        applyEvaluationCpuLimit(request.timeoutMs);
    } else {
        applyResourceLimits(request.timeoutMs);
    }
    // The request is read and the limits are set; nothing after this point needs the
    // filesystem or the network.
    if (!withInit) {
        sandboxNow();
    }

    SchemeRunStats stats;
    QByteArray response;
    try {
        response = runSchemeRequest(request, &stats);
    } catch (const std::bad_alloc&) {
        response = errorResponse(ExtensionError{codes::kSchemeError,
                                                QStringLiteral("out of memory"), {}, 0});
    }
    if (qEnvironmentVariableIsSet("ZINC_EXTENSION_HOST_STATS")) {
        std::fprintf(stderr, "zinc-extension-host: bootstrap %lld ms, run %lld ms%s\n",
                     static_cast<long long>(stats.bootstrapMs),
                     static_cast<long long>(stats.runMs), stats.timedOut ? ", timed out" : "");
    }
    return writeResponse(response);
}
