// Misbehaving stand-in for zinc-extension-host, for ExtensionHostClient tests.
// The mode comes from ZINC_FAKE_HOST_MODE; the request on stdin is read and ignored.

#include "extensions/ExtensionProtocol.hpp"

#include <QByteArray>
#include <QThread>

#include <cstdio>
#include <cstdlib>
#include <string>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace {

void writeAll(const QByteArray& bytes) {
    std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stdout);
    std::fflush(stdout);
}

void drainStdin() {
    char chunk[4096];
    while (std::fread(chunk, 1, sizeof chunk, stdin) > 0) {
    }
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
        std::abort();
    }
    const char* after = std::getenv("ZINC_FAKE_AFTER");
    if (after && std::string(after) == "crash") {
        std::abort();
    }
    hangForever();
}

// --repl modes: answer the first eval frame badly (or not at all), never draining stdin.
int runRepl(const std::string& mode) {
    using namespace zinc::extensions;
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
        std::abort();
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
    if (argc > 1 && std::string(argv[1]) == "--repl") {
        return runRepl(mode);
    }
    if (mode == "no-ready") {
        hangForever();
    }
    writeAll(encodeFrame(serializeReadyFrame()));
    drainStdin();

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
        std::abort();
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
