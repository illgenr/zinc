// Helper control protocol (ExtensionProtocol.hpp / ReplProtocol.hpp): the ready frame on both
// helpers, init files, unlimited deadlines. These drive the helper binaries over raw frames,
// since the control frames are below what SchemeReplSession / ExtensionHostClient expose.

#include "extensions/ExtensionProtocol.hpp"
#include "extensions/ReplProtocol.hpp"
#include "fixtures.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <optional>

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

class RawHelper {
public:
    RawHelper(const QString& program, const QStringList& args,
              const QProcessEnvironment& env = QProcessEnvironment::systemEnvironment()) {
        process_.setProcessEnvironment(env);
        process_.start(program, args);
        REQUIRE(process_.waitForStarted(10000));
    }
    ~RawHelper() {
        process_.closeWriteChannel();
        if (!process_.waitForFinished(5000)) {
            process_.kill();
            process_.waitForFinished(5000);
        }
    }

    void send(const QByteArray& payload) {
        process_.write(encodeFrame(payload));
        process_.waitForBytesWritten(5000);
    }
    void closeInput() { process_.closeWriteChannel(); }

    // The next frame's payload, or nullopt on EOF / timeout.
    std::optional<QByteArray> next(int timeoutMs = 30000) {
        QElapsedTimer timer;
        timer.start();
        for (;;) {
            const FrameRead frame = decodeFrame(buffer_, limits::kMaxResponseFrameBytes * 2);
            if (frame.status == FrameStatus::Complete) {
                buffer_.remove(0, frame.consumed);
                return frame.payload;
            }
            const qint64 left = timeoutMs - timer.elapsed();
            if (left <= 0) {
                return std::nullopt;
            }
            if (!process_.waitForReadyRead(static_cast<int>(std::min<qint64>(left, 200)))
                && process_.state() == QProcess::NotRunning) {
                buffer_.append(process_.readAllStandardOutput());
                if (decodeFrame(buffer_, limits::kMaxResponseFrameBytes * 2).status
                    != FrameStatus::Complete) {
                    return std::nullopt;
                }
                continue;
            }
            buffer_.append(process_.readAllStandardOutput());
        }
    }

    QByteArray need(int timeoutMs = 30000) {
        const auto frame = next(timeoutMs);
        REQUIRE(frame.has_value());
        return *frame;
    }

    void needReady() {
        const auto ready = parseHelperControlFrame(need());
        REQUIRE(ready.has_value());
        REQUIRE(ready->kind == HelperControlKind::Ready);
    }

    ReplReply eval(const QString& source, int timeoutMs = 5000) {
        send(serializeReplRequest(ReplRequest{++id_, source, timeoutMs}));
        auto reply = parseReplReply(need());
        REQUIRE(reply.is_ok());
        return std::move(reply).unwrap();
    }

    ReplInitReply init(const QString& path) {
        send(serializeReplInitRequest(ReplInitRequest{++id_, path}));
        auto reply = parseReplInitReply(need());
        REQUIRE(reply.is_ok());
        REQUIRE(reply.unwrap().id == id_);
        return std::move(reply).unwrap();
    }

    QProcess& process() { return process_; }

private:
    QProcess process_;
    QByteArray buffer_;
    quint64 id_ = 0;
};

QString writeFile(const QTemporaryDir& dir, const QString& name, const QString& text) {
    const QString path = dir.filePath(name);
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write(text.toUtf8());
    return path;
}

QString codeOf(const ReplReply& reply) {
    return reply.error ? reply.error->code : QString();
}

const QString kBiwa = QStringLiteral(ZINC_EXTENSION_HOST_PATH);

RunRequest commandRequest(const QString& source, int timeoutMs = 10000) {
    RunRequest request = sourceRequest(source, "c", {});
    request.timeoutMs = timeoutMs;
    return request;
}

}  // namespace

TEST_CASE("the Biwa helper writes the ready frame first, in both modes", "[extensions][control]") {
    {
        RawHelper repl(kBiwa, {QStringLiteral("--repl")});
        repl.needReady();
        CHECK(repl.eval("(+ 1 2)").value == QStringLiteral("3"));
    }
    {
        RawHelper oneShot(kBiwa, {});
        oneShot.needReady();
        oneShot.send(serializeRequest(commandRequest(
            "(define-command \"c\" (lambda () (message \"hi\")))")));
        oneShot.closeInput();
        const RunOutcome outcome = parseResponse(oneShot.need(), {});
        REQUIRE(outcome.ok());
        CHECK(outcome.result->text == QStringLiteral("hi"));
    }
}

TEST_CASE("the Biwa REPL answers init with unsupported and keeps working", "[extensions][control]") {
    RawHelper repl(kBiwa, {QStringLiteral("--repl")});
    repl.needReady();
    const ReplInitReply reply = repl.init(QStringLiteral("/nonexistent/init.scm"));
    REQUIRE_FALSE(reply.ok());
    CHECK(reply.error->code == codes::kUnsupported);
    CHECK(repl.eval("(* 6 7)").value == QStringLiteral("42"));
}

TEST_CASE("the Biwa helper ignores initPath: no initDone frame, entry runs",
          "[extensions][control]") {
    RawHelper oneShot(kBiwa, {});
    oneShot.needReady();
    RunRequest request = commandRequest("(define-command \"c\" (lambda () (message \"ran\")))");
    request.initPath = QStringLiteral("/nonexistent/init.scm");
    oneShot.send(serializeRequest(request));
        oneShot.closeInput();
    const QByteArray first = oneShot.need();
    CHECK_FALSE(parseHelperControlFrame(first).has_value());
    const RunOutcome outcome = parseResponse(first, {});
    REQUIRE(outcome.ok());
    CHECK(outcome.result->text == QStringLiteral("ran"));
}

TEST_CASE("the Biwa REPL accepts an unlimited eval", "[extensions][control]") {
    RawHelper repl(kBiwa, {QStringLiteral("--repl")});
    repl.needReady();
    const ReplReply reply = repl.eval("(+ 20 22)", limits::kUnlimitedTimeoutMs);
    REQUIRE(reply.ok());
    CHECK(reply.value == QStringLiteral("42"));
}

#ifdef ZINC_EXTENSION_GAMBIT_HOST_PATH

namespace {

const QString kGambit = QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH);

QProcessEnvironment withEnv(const QString& name, const QString& value) {
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert(name, value);
    return env;
}

}  // namespace

TEST_CASE("the Gambit helper writes the ready frame first, in both modes", "[extensions][control][gambit]") {
    {
        RawHelper repl(kGambit, {QStringLiteral("--repl")});
        repl.needReady();
        CHECK(repl.eval("(+ 1 2)").value == QStringLiteral("3"));
    }
    {
        RawHelper oneShot(kGambit, {});
        oneShot.needReady();
        oneShot.send(serializeRequest(commandRequest(
            "(define-command \"c\" (lambda () (message \"hi\")))")));
        oneShot.closeInput();
        const QByteArray response = oneShot.need();
        CHECK_FALSE(parseHelperControlFrame(response).has_value());  // no initDone without init
        const RunOutcome outcome = parseResponse(response, {});
        REQUIRE(outcome.ok());
        CHECK(outcome.result->text == QStringLiteral("hi"));
        CHECK_FALSE(oneShot.next(500).has_value());
    }
}

TEST_CASE("Gambit REPL init defines what later evals use", "[extensions][control][gambit]") {
    QTemporaryDir dir;
    const QString path = writeFile(dir, "init.scm",
                                   "(define (twice x) (* 2 x))\n(display \"loaded\")\n");
    RawHelper repl(kGambit, {QStringLiteral("--repl")});
    repl.needReady();
    const ReplInitReply init = repl.init(path);
    REQUIRE(init.ok());
    CHECK(init.output == QStringLiteral("loaded"));
    CHECK(repl.eval("(twice 21)").value == QStringLiteral("42"));
}

TEST_CASE("Gambit REPL init errors name the file and line, keep earlier definitions and the session",
          "[extensions][control][gambit]") {
    QTemporaryDir dir;
    const QString path = writeFile(dir, "init.scm",
                                   "(define before 1)\n\n(display \"hello\")\n(car 5)\n(define after 2)\n");
    RawHelper repl(kGambit, {QStringLiteral("--repl")});
    repl.needReady();
    const ReplInitReply init = repl.init(path);
    REQUIRE_FALSE(init.ok());
    CHECK(init.error->code == codes::kInitError);
    CHECK(init.error->message.contains(path));
    CHECK(init.error->message.contains(QStringLiteral("car")));
    CHECK(init.error->line == 4);
    CHECK(init.output == QStringLiteral("hello"));
    CHECK(repl.eval("before").value == QStringLiteral("1"));
    const ReplReply after = repl.eval("after");
    CHECK(codeOf(after) == codes::kSchemeError);  // never reached
    CHECK(repl.eval("(+ before 1)").value == QStringLiteral("2"));
}

TEST_CASE("Gambit REPL init reports a syntax error at its line and evaluates nothing",
          "[extensions][control][gambit]") {
    QTemporaryDir dir;
    const QString path = writeFile(dir, "init.scm", "(define a 1)\n\n(define b (\n");
    RawHelper repl(kGambit, {QStringLiteral("--repl")});
    repl.needReady();
    const ReplInitReply init = repl.init(path);
    REQUIRE_FALSE(init.ok());
    CHECK(init.error->code == codes::kInitError);
    CHECK(init.error->message.contains(path));
    CHECK(init.error->line == 3);
    CHECK(codeOf(repl.eval("a")) == codes::kSchemeError);
    CHECK(repl.eval("(+ 1 1)").value == QStringLiteral("2"));
}

TEST_CASE("Gambit REPL init with a missing file is ok and empty", "[extensions][control][gambit]") {
    QTemporaryDir dir;
    RawHelper repl(kGambit, {QStringLiteral("--repl")});
    repl.needReady();
    const ReplInitReply init = repl.init(dir.filePath("absent.scm"));
    CHECK(init.ok());
    CHECK(init.output.isEmpty());
    CHECK(repl.eval("(+ 1 1)").value == QStringLiteral("2"));
}

TEST_CASE("Gambit init rejects an oversized file", "[extensions][control][gambit]") {
    QTemporaryDir dir;
    const QString path = writeFile(dir, "init.scm",
                                   QString(limits::kMaxSourceBytes + 1, QLatin1Char(';')));
    RawHelper repl(kGambit, {QStringLiteral("--repl")});
    repl.needReady();
    const ReplInitReply init = repl.init(path);
    REQUIRE_FALSE(init.ok());
    CHECK(init.error->code == codes::kInitError);
    CHECK(init.error->message.contains(path));
    CHECK(repl.eval("(+ 1 1)").value == QStringLiteral("2"));
}

TEST_CASE("ZINC_GAMBIT_NO_INIT skips init in both modes", "[extensions][control][gambit]") {
    QTemporaryDir dir;
    const QString path = writeFile(dir, "init.scm", "(define loaded 1)\n(car 5)\n");
    const auto env = withEnv("ZINC_GAMBIT_NO_INIT", "1");
    {
        RawHelper repl(kGambit, {QStringLiteral("--repl")}, env);
        repl.needReady();
        const ReplInitReply init = repl.init(path);
        CHECK(init.ok());
        CHECK(codeOf(repl.eval("loaded")) == codes::kSchemeError);
    }
    {
        RawHelper oneShot(kGambit, {}, env);
        oneShot.needReady();
        RunRequest request = commandRequest("(define-command \"c\" (lambda () (message \"ok\")))");
        request.initPath = path;
        oneShot.send(serializeRequest(request));
        oneShot.closeInput();
        const auto done = parseHelperControlFrame(oneShot.need());
        REQUIRE(done.has_value());
        CHECK(done->kind == HelperControlKind::InitDone);
        CHECK(done->ok);
        CHECK(parseResponse(oneShot.need(), {}).ok());
    }
}

TEST_CASE("a one-shot command sees what its init file defined", "[extensions][control][gambit]") {
    QTemporaryDir dir;
    const QString path = writeFile(dir, "init.scm", "(define (greet n) (string-append \"hi \" n))\n");
    RawHelper oneShot(kGambit, {});
    oneShot.needReady();
    RunRequest request = commandRequest(
        "(define-command \"c\" (lambda () (message (greet \"there\"))))");
    request.initPath = path;
    oneShot.send(serializeRequest(request));
        oneShot.closeInput();
    const auto done = parseHelperControlFrame(oneShot.need());
    REQUIRE(done.has_value());
    CHECK(done->kind == HelperControlKind::InitDone);
    CHECK(done->ok);
    const RunOutcome outcome = parseResponse(oneShot.need(), {});
    REQUIRE(outcome.ok());
    CHECK(outcome.result->text == QStringLiteral("hi there"));
}

TEST_CASE("a failing init stops a one-shot before the entry runs", "[extensions][control][gambit]") {
    QTemporaryDir dir;
    const QString marker = dir.filePath("marker");
    const QString path = writeFile(dir, "init.scm", "(define ok 1)\n(vector-ref (vector) 3)\n");
    RawHelper oneShot(kGambit, {});
    oneShot.needReady();
    RunRequest request = commandRequest(
        QStringLiteral("(call-with-output-file \"%1\" (lambda (p) (display \"ran\" p)))\n"
                       "(define-command \"c\" (lambda () (message \"ran\")))")
            .arg(marker));
    request.initPath = path;
    oneShot.send(serializeRequest(request));
        oneShot.closeInput();
    const auto done = parseHelperControlFrame(oneShot.need());
    REQUIRE(done.has_value());
    CHECK(done->kind == HelperControlKind::InitDone);
    CHECK_FALSE(done->ok);
    const RunOutcome outcome = parseResponse(oneShot.need(), {});
    REQUIRE_FALSE(outcome.ok());
    CHECK(outcome.error->code == codes::kInitError);
    CHECK(outcome.error->message.contains(path));
    CHECK(outcome.error->line == 2);
    CHECK_FALSE(QFile::exists(marker));
}

TEST_CASE("an unlimited eval outlives the default deadline and a 2 second loop",
          "[extensions][control][gambit][timeout]") {
    RawHelper repl(kGambit, {QStringLiteral("--repl")});
    repl.needReady();
    QElapsedTimer timer;
    timer.start();
    const ReplReply reply = repl.eval(
        "(let loop ((t (real-time))) (if (< (- (real-time) t) 2.) (loop t) 'done))",
        limits::kUnlimitedTimeoutMs);
    REQUIRE(reply.ok());
    CHECK(reply.value == QStringLiteral("done"));
    CHECK(timer.elapsed() >= 1900);
    CHECK(repl.eval("(+ 1 1)").value == QStringLiteral("2"));  // session still alive
}

#endif
