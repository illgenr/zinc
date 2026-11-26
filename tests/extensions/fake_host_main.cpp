// Misbehaving stand-in for zinc-extension-host, for ExtensionHostClient tests.
// The mode comes from ZINC_FAKE_HOST_MODE; the request on stdin is read and ignored.

#include "extensions/ExtensionProtocol.hpp"

#include <QByteArray>
#include <QThread>

#include <cstdio>
#include <cstdlib>
#include <string>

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

}  // namespace

int main() {
    using namespace zinc::extensions;
    const char* env = std::getenv("ZINC_FAKE_HOST_MODE");
    const std::string mode = env ? env : "";
    drainStdin();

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
