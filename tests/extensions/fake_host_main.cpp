// Misbehaving stand-in for zinc-extension-host, for ExtensionHostClient tests.
// The mode comes from ZINC_FAKE_HOST_MODE; the request on stdin is read and ignored.

#include "extensions/ExtensionProtocol.hpp"
#include "extensions/ReplProtocol.hpp"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QThread>

#include <cstdio>
#include <cstdlib>
#include <string>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

void writeAll(const QByteArray& bytes) {
    std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stdout);
    std::fflush(stdout);
}

// Reads one frame from stdin; false on EOF.
bool readFrame() {
    unsigned char header[4];
    if (std::fread(header, 1, 4, stdin) != 4) {
        return false;
    }
    const size_t length = (size_t(header[0]) << 24) | (size_t(header[1]) << 16)
                          | (size_t(header[2]) << 8) | size_t(header[3]);
    std::string payload(length, '\0');
    return std::fread(payload.data(), 1, length, stdin) == length;
}

[[noreturn]] void hangForever();

// A real crash (QProcess::CrashExit). On Windows std::abort() is a plain exit with code 3.
[[noreturn]] void crashNow() {
#if defined(_WIN32)
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);  // no error-reporting delay
    *static_cast<volatile int*>(nullptr) = 1;
#endif
    std::abort();
}

bool readPayload(QByteArray* out) {
    unsigned char header[4];
    if (std::fread(header, 1, 4, stdin) != 4) {
        return false;
    }
    const size_t length = (size_t(header[0]) << 24) | (size_t(header[1]) << 16)
                          | (size_t(header[2]) << 8) | size_t(header[3]);
    out->resize(static_cast<qsizetype>(length));
    return std::fread(out->data(), 1, length, stdin) == length;
}

void logLine(const QByteArray& line) {
    const char* path = std::getenv("ZINC_FAKE_API_LOG");
    if (!path) {
        return;
    }
    if (FILE* f = std::fopen(path, "ab")) {
        std::fwrite(line.constData(), 1, static_cast<size_t>(line.size()), f);
        std::fwrite("\n", 1, 1, f);
        std::fclose(f);
    }
}

// Application API modes (ReplProtocol.hpp): the ready frame advertises "api" (and the complete
// assist op), every eval makes the call(s) the mode names, waits for the reply and then answers
// the eval with the reply's JSON as its output. Replies are also appended to $ZINC_FAKE_API_LOG.
int runApiRepl(const std::string& mode) {
    using namespace zinc::extensions;
    const bool advertise = mode != "api-unadvertised";
    writeAll(encodeFrame(serializeReadyFrame({QStringLiteral("complete")}, advertise ? 1 : 0)));
    quint64 apiId = 0;
    const auto call = [&](const QString& method, const QJsonObject& params) {
        writeAll(encodeFrame(serializeReplApiRequest(ReplApiRequest{++apiId, method, params})));
    };
    const auto readReply = [&]() -> QByteArray {
        QByteArray payload;
        if (!readPayload(&payload)) {
            std::exit(0);
        }
        logLine(payload);
        return payload;
    };
    for (;;) {
        QByteArray payload;
        if (!readPayload(&payload)) {
            return 0;
        }
        auto message = parseReplMessage(payload);
        if (message.is_err()) {
            continue;
        }
        const ReplMessage m = std::move(message).unwrap();
        if (const auto* assist = std::get_if<ReplAssistRequest>(&m)) {
            ReplAssistReply reply;
            reply.kind = assist->kind;
            reply.wire.id = assist->id;
            reply.wire.items = QJsonArray{QJsonObject{{QStringLiteral("label"), QStringLiteral("assisted")}}};
            writeAll(encodeFrame(serializeReplAssistReply(reply)));
            continue;
        }
        const auto* eval = std::get_if<ReplRequest>(&m);
        if (!eval) {
            continue;
        }
        QString output;
        const QJsonObject params{{QStringLiteral("source"), eval->source}};
        if (mode == "api-hang") {
            call(QStringLiteral("test.echo"), params);
            hangForever();
        } else if (mode == "api-overlap") {
            call(QStringLiteral("test.echo"), params);
            call(QStringLiteral("test.echo"), params);
            const QByteArray first = readReply();
            const QByteArray second = readReply();
            output = QString::fromUtf8(first) + QStringLiteral("\n") + QString::fromUtf8(second);
        } else if (mode == "api-reuse-id") {
            call(QStringLiteral("test.echo"), params);
            readReply();
            writeAll(encodeFrame(serializeReplApiRequest(ReplApiRequest{apiId, QStringLiteral("test.echo"), params})));
            hangForever();
        } else if (mode == "api-two-calls") {
            call(QStringLiteral("test.echo"), params);
            const QByteArray first = readReply();
            call(QStringLiteral("test.echo"), QJsonObject{{QStringLiteral("second"), true}});
            const QByteArray second = readReply();
            output = QString::fromUtf8(first) + QStringLiteral("\n") + QString::fromUtf8(second);
        } else if (mode == "api-idle") {
            // Reply to the eval first, then call with nobody evaluating.
            ReplReply reply;
            reply.id = eval->id;
            writeAll(encodeFrame(serializeReplReply(reply)));
            call(QStringLiteral("test.echo"), params);
            readReply();
            continue;
        } else if (mode == "api-unadvertised") {
            call(QStringLiteral("test.echo"), params);
            hangForever();
        } else if (mode == "api-error-after") {
            // A successful call, then the evaluation fails: the call stays committed.
            call(QStringLiteral("test.echo"), params);
            output = QString::fromUtf8(readReply());
            ReplReply reply;
            reply.id = eval->id;
            reply.output = output;
            reply.error = ExtensionError{codes::kSchemeError, QStringLiteral("boom after the call"), {}, 3};
            writeAll(encodeFrame(serializeReplReply(reply)));
            continue;
        } else {  // api-echo
            call(QStringLiteral("test.echo"), params);
            output = QString::fromUtf8(readReply());
        }
        ReplReply reply;
        reply.id = eval->id;
        reply.output = output;
        writeAll(encodeFrame(serializeReplReply(reply)));
    }
}

[[noreturn]] void hangForever() {
    for (;;) {
        QThread::sleep(1);
    }
}

// Runs `sleep 30` in the background (same process group as this helper) and records its pid in
// $ZINC_FAKE_PIDFILE; then crashes (ZINC_FAKE_AFTER=crash) or hangs.
[[noreturn]] void spawnChildThenMisbehave() {
    const char* pidFile = std::getenv("ZINC_FAKE_PIDFILE");
    const std::string command = std::string("sleep 30 & echo $! > '") + (pidFile ? pidFile : "/dev/null") + "'";
    if (std::system(command.c_str()) != 0) {
        crashNow();
    }
    const char* after = std::getenv("ZINC_FAKE_AFTER");
    if (after && std::string(after) == "crash") {
        crashNow();
    }
    hangForever();
}

// --repl modes: answer the first eval frame badly (or not at all), never draining stdin.
int runRepl(const std::string& mode) {
    using namespace zinc::extensions;
    if (mode.rfind("api-", 0) == 0) {
        return runApiRepl(mode);
    }
    if (mode == "no-ready") {
        hangForever();
    }
    writeAll(encodeFrame(serializeReadyFrame()));
    if (!readFrame()) {
        return 0;
    }
    if (mode == "spawn-child") {
        spawnChildThenMisbehave();
    }
    if (mode == "late-reply") {
        QThread::msleep(600);
        writeAll(encodeFrame(R"({"protocol":1,"id":1,"ok":true,"output":"late"})"));
        hangForever();
    }
    if (mode == "crash") {
        crashNow();
    }
    if (mode == "hang") {
        for (;;) {
            QThread::sleep(1);
        }
    }
    if (mode == "garbage") {
        writeAll(encodeFrame("this is not json"));
    } else if (mode == "wrong-id") {
        writeAll(encodeFrame(R"({"protocol":1,"id":999,"ok":true,"output":""})"));
    } else if (mode == "oversize-header") {
        writeAll(QByteArray(4, '\xff'));
    } else if (mode == "exit") {
        return 0;
    }
    for (;;) {
        QThread::sleep(1);
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    using namespace zinc::extensions;
    const char* env = std::getenv("ZINC_FAKE_HOST_MODE");
    const std::string mode = env ? env : "";
#if defined(_WIN32)
    _setmode(_fileno(stdin), _O_BINARY);  // frames are binary; text mode rewrites 0x0A and 0x1A
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    if (argc > 1 && std::string(argv[1]) == "--repl") {
        return runRepl(mode);
    }
    if (mode == "no-ready") {
        hangForever();
    }
    writeAll(encodeFrame(serializeReadyFrame()));
    readFrame();

    if (mode == "spawn-child") {
        spawnChildThenMisbehave();
    }
    if (mode == "slow-init") {
        // An init that outlasts the command's own deadline, then a normal answer.
        QThread::msleep(1500);
        writeAll(encodeFrame(serializeInitDoneFrame(true)));
        writeAll(encodeFrame(R"({"protocol":1,"ok":true,"result":{"kind":"message","text":"after init"}})"));
        return 0;
    }
    if (mode == "init-hang") {
        hangForever();
    }
    if (mode == "crash") {
        crashNow();
    }
    if (mode == "hang") {
        for (;;) {
            QThread::sleep(1);
        }
    }
    if (mode == "garbage") {
        writeAll(encodeFrame("this is not json"));
        return 0;
    }
    if (mode == "no-frame") {
        writeAll("{}");  // shorter than a frame header
        return 0;
    }
    if (mode == "two-frames") {
        const QByteArray ok = R"({"protocol":1,"ok":true,"result":{"kind":"message","text":"a"}})";
        writeAll(encodeFrame(ok) + encodeFrame(ok));
        return 0;
    }
    if (mode == "oversize-header") {
        QByteArray header(4, '\xff');
        writeAll(header);
        return 0;
    }
    if (mode == "unauthorized") {
        writeAll(encodeFrame(R"({"protocol":1,"ok":true,"result":{"kind":"replaceSelection","text":"x"}})"));
        return 0;
    }
    if (mode == "exit-code") {
        writeAll(encodeFrame(R"({"protocol":1,"ok":true,"result":{"kind":"message","text":"a"}})"));
        return 7;
    }
    if (mode == "stderr-flood") {
        const std::string line(1024, 'e');
        for (int i = 0; i < 1024; ++i) {
            std::fprintf(stderr, "%s\n", line.c_str());
        }
        writeAll(encodeFrame(R"({"protocol":1,"ok":true,"result":{"kind":"message","text":"done"}})"));
        return 0;
    }
    std::fprintf(stderr, "unknown ZINC_FAKE_HOST_MODE\n");
    return 9;
}
