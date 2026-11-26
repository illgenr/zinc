#include "extensions/SchemeRuntime.hpp"

#include <QElapsedTimer>
#include <QFile>
#include <QJSEngine>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>

#include <condition_variable>
#include <mutex>
#include <thread>

namespace zinc::extensions {

namespace {

QString readResource(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

// The polyfills, the interpreter core and the bootstrap share one function scope so nothing
// they declare becomes a global, and the bootstrap's final `return` yields the run function.
QString runtimeProgram() {
    const QString polyfills =
        readResource(QStringLiteral(":/zinc/extensions/zinc_es_polyfills.js"));
    const QString core = readResource(QStringLiteral(":/zinc/extensions/biwascheme-core.js"));
    const QString bootstrap =
        readResource(QStringLiteral(":/zinc/extensions/zinc_scheme_bootstrap.js"));
    if (polyfills.isEmpty() || core.isEmpty() || bootstrap.isEmpty()) {
        return {};
    }
    return QStringLiteral("(function () {\n\"use strict\";\n") + polyfills + QStringLiteral("\n")
           + core + QStringLiteral("\n")
           + bootstrap + QStringLiteral("\n})()");
}

QByteArray errorReply(const QString& code, const QString& message) {
    const QJsonObject reply{
        {QStringLiteral("protocol"), kProtocolVersion},
        {QStringLiteral("ok"), false},
        {QStringLiteral("error"),
         QJsonObject{{QStringLiteral("code"), code},
                     {QStringLiteral("message"), message.left(1024)}}},
    };
    return QJsonDocument(reply).toJson(QJsonDocument::Compact);
}

// Interrupts the engine when the deadline passes; stops early when the run finishes.
class Watchdog {
public:
    Watchdog(QJSEngine& engine, int timeoutMs)
        : thread_([this, &engine, timeoutMs] {
              std::unique_lock lock(mutex_);
              if (!cv_.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                                [this] { return done_; })) {
                  fired_ = true;
                  engine.setInterrupted(true);
              }
          }) {}

    ~Watchdog() { stop(); }

    void stop() {
        {
            std::lock_guard lock(mutex_);
            done_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    bool fired() {
        std::lock_guard lock(mutex_);
        return fired_;
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    bool done_ = false;
    bool fired_ = false;
    std::thread thread_;
};

}  // namespace

QString schemeRuntimeDescription() {
    return QStringLiteral("BiwaScheme 0.8.3 core on QJSEngine %1").arg(QString::fromLatin1(qVersion()));
}

QByteArray runSchemeRequest(const RunRequest& request, SchemeRunStats* stats) {
    SchemeRunStats localStats;
    SchemeRunStats& s = stats ? *stats : localStats;

    const QString program = runtimeProgram();
    if (program.isEmpty()) {
        return errorReply(codes::kRuntimeUnavailable,
                          QStringLiteral("embedded Scheme runtime is missing"));
    }

    // A fresh engine per run, with no Qt extensions installed (no console, no Qt.*, no
    // timers), so the only JavaScript reachable is the ECMAScript built-ins.
    QJSEngine engine;
    Watchdog watchdog(engine, request.timeoutMs);

    QElapsedTimer timer;
    timer.start();
    const QJSValue run = engine.evaluate(program, QStringLiteral("zinc-scheme-runtime.js"));
    s.bootstrapMs = timer.restart();
    if (run.isError() || !run.isCallable()) {
        watchdog.stop();
        if (watchdog.fired()) {
            s.timedOut = true;
            return errorReply(codes::kTimeout, QStringLiteral("command timed out"));
        }
        return errorReply(codes::kRuntimeUnavailable,
                          QStringLiteral("Scheme runtime failed to start: %1 (line %2)")
                              .arg(run.toString())
                              .arg(run.property(QStringLiteral("lineNumber")).toInt()));
    }

    const QJsonObject runtimeRequest{
        {QStringLiteral("apiVersion"), kApiVersion},
        {QStringLiteral("capabilities"), QJsonArray::fromStringList(request.capabilities)},
        {QStringLiteral("input"), request.input},
        // In UTF-16 units, each at most 3 UTF-8 bytes.
        {QStringLiteral("logLimit"), static_cast<int>(limits::kMaxLogBytes / 3)},
    };
    const QJSValue reply = run.call({
        QJSValue(request.source),
        QJSValue(request.entry),
        QJSValue(QString::fromUtf8(QJsonDocument(runtimeRequest).toJson(QJsonDocument::Compact))),
    });
    s.runMs = timer.elapsed();
    watchdog.stop();

    if (watchdog.fired()) {
        s.timedOut = true;
        return errorReply(codes::kTimeout,
                          QStringLiteral("command did not finish within %1 ms")
                              .arg(request.timeoutMs));
    }
    if (reply.isError() || !reply.isString()) {
        return errorReply(codes::kSchemeError,
                          QStringLiteral("Scheme runtime failed: %1").arg(reply.toString()));
    }
    return reply.toString().toUtf8();
}

}  // namespace zinc::extensions
