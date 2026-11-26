// zinc-extension-host: runs one extension command and exits.
//
// Reads one request frame from stdin, runs it in a fresh Scheme runtime and writes one
// response frame to stdout (see ExtensionProtocol.hpp). It never opens the profile, a
// workspace or the network; the app sends the extension source and input as data.
// Diagnostics go to stderr, which the app drains and caps separately. Note text is never
// written to stderr.

#include "extensions/ExtensionProtocol.hpp"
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
#endif

namespace {

using namespace zinc::extensions;

// Address-space cap for the helper. Enforced on Linux only; elsewhere the app's timeout and
// kill are the only limits (see src/extensions/RUNTIME_FINDINGS.md).
constexpr long long kDefaultMemoryLimitMb = 1024;

void applyResourceLimits(int timeoutMs) {
#if defined(Q_OS_LINUX)
    long long limitMb = kDefaultMemoryLimitMb;
    if (const char* env = std::getenv("ZINC_EXTENSION_MEMORY_MB")) {
        limitMb = std::max(64LL, std::atoll(env));
    }
    const rlim_t bytes = static_cast<rlim_t>(limitMb) * 1024 * 1024;
    rlimit as{bytes, bytes};
    setrlimit(RLIMIT_AS, &as);
    // CPU time backstop in case the watchdog cannot interrupt (whole seconds, rounded up).
    const rlim_t cpuSeconds = static_cast<rlim_t>(timeoutMs / 1000 + 2);
    rlimit cpu{cpuSeconds, cpuSeconds + 1};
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
