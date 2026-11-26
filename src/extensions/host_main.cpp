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
#include "extensions/ReplProtocol.hpp"
#include "extensions/SchemeRuntime.hpp"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(Q_OS_WIN)
#include <fcntl.h>
#include <io.h>
#endif
#if defined(Q_OS_LINUX)
#include <sys/resource.h>
#include <sys/time.h>
#endif

namespace {

using namespace zinc::extensions;

// Address-space cap for the helper. Enforced on Linux only; elsewhere the app's timeout and
// kill are the only limits (see src/extensions/RUNTIME_FINDINGS.md).
constexpr long long kDefaultMemoryLimitMb = 1024;

void applyMemoryLimit() {
#if defined(Q_OS_LINUX)
    long long limitMb = kDefaultMemoryLimitMb;
    if (const char* env = std::getenv("ZINC_EXTENSION_MEMORY_MB")) {
        limitMb = std::max(64LL, std::atoll(env));
    }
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

// Reads exactly one frame from stdin. Returns false on EOF, oversize or a short read.
bool readRequestFrame(QByteArray* payload) {
    QByteArray buffer;
    char chunk[64 * 1024];
    for (;;) {
        const FrameRead frame = decodeFrame(buffer, limits::kMaxRequestFrameBytes);
        if (frame.status == FrameStatus::Complete) {
            *payload = frame.payload;
            return true;
        }
        if (frame.status == FrameStatus::TooLarge) {
            return false;
        }
        const size_t n = std::fread(chunk, 1, sizeof chunk, stdin);
        if (n == 0) {
            return false;
        }
        buffer.append(chunk, static_cast<qsizetype>(n));
    }
}

// Reads one frame of at most `maxPayloadBytes`. fread returns once it has the bytes asked
// for, so this never waits for more input than the frame holds.
enum class ReadResult { Frame, Eof, Invalid };

ReadResult readExactFrame(QByteArray* payload, qsizetype maxPayloadBytes) {
    unsigned char header[4];
    const size_t got = std::fread(header, 1, sizeof header, stdin);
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
        && std::fread(payload->data(), 1, static_cast<size_t>(length), stdin)
               != static_cast<size_t>(length)) {
        return ReadResult::Invalid;
    }
    return ReadResult::Frame;
}

int writeResponse(const QByteArray& payload) {
    const QByteArray frame = encodeFrame(payload);
    const size_t written = std::fwrite(frame.constData(), 1, static_cast<size_t>(frame.size()), stdout);
    std::fflush(stdout);
    return written == static_cast<size_t>(frame.size()) ? 0 : 3;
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

// Serves eval frames until stdin closes (exit 0), a frame is unreadable (exit 2) or an
// evaluation times out (its reply is written, then exit 0).
int runRepl() {
    applyMemoryLimit();
    SchemeRepl repl;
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
        auto parsed = parseReplRequest(payload);
        if (parsed.is_err()) {
            ReplReply reply;
            reply.error = parsed.unwrap_err();
            if (const int rc = writeResponse(serializeReplReply(reply)); rc != 0) {
                return rc;
            }
            continue;
        }
        const ReplRequest request = std::move(parsed).unwrap();
        applyEvaluationCpuLimit(request.timeoutMs);
        SchemeRunStats stats;
        const ReplReply reply = repl.evaluate(request, &stats);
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
    QCoreApplication app(argc, argv);
    // The interpreter core uses functions before their declaration (valid JavaScript); V4
    // warns about each one on stderr.
    QLoggingCategory::setFilterRules(QStringLiteral("qt.qml.usedbeforedeclared=false"));

    if (argc > 1 && std::strcmp(argv[1], "--repl") == 0) {
        return runRepl();
    }

    QByteArray payload;
    if (!readRequestFrame(&payload)) {
        std::fputs("zinc-extension-host: no valid request frame on stdin\n", stderr);
        return 2;
    }
    auto parsed = parseRequest(payload);
    if (parsed.is_err()) {
        return writeResponse(errorResponse(parsed.unwrap_err()));
    }
    const RunRequest request = std::move(parsed).unwrap();
    applyResourceLimits(request.timeoutMs);

    SchemeRunStats stats;
    const QByteArray response = runSchemeRequest(request, &stats);
    if (qEnvironmentVariableIsSet("ZINC_EXTENSION_HOST_STATS")) {
        std::fprintf(stderr, "zinc-extension-host: bootstrap %lld ms, run %lld ms%s\n",
                     static_cast<long long>(stats.bootstrapMs),
                     static_cast<long long>(stats.runMs), stats.timedOut ? ", timed out" : "");
    }
    return writeResponse(response);
}
