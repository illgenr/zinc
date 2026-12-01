#include "extensions/SchemeRuntime.hpp"

#include <QElapsedTimer>
#include <QFile>
#include <QJSEngine>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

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
              if (timeoutMs <= limits::kUnlimitedTimeoutMs) {
                  cv_.wait(lock, [this] { return done_; });  // no deadline
                  return;
              }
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
    const QJSValue runtime = engine.evaluate(program, QStringLiteral("zinc-scheme-runtime.js"));
    const QJSValue run = runtime.property(QStringLiteral("run"));
    s.bootstrapMs = timer.restart();
    if (runtime.isError() || !run.isCallable()) {
        watchdog.stop();
        if (watchdog.fired()) {
            s.timedOut = true;
            return errorReply(codes::kTimeout, QStringLiteral("command timed out"));
        }
        return errorReply(codes::kRuntimeUnavailable,
                          QStringLiteral("Scheme runtime failed to start: %1 (line %2)")
                              .arg(runtime.toString())
                              .arg(runtime.property(QStringLiteral("lineNumber")).toInt()));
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

QString schemeRuntimeStartError() {
    return runtimeProgram().isEmpty() ? QStringLiteral("embedded Scheme runtime is missing")
                                      : QString();
}

ReplInitReply runSchemeInit(const QString&, SchemeRunStats*) {
    ReplInitReply reply;
    reply.error = ExtensionError{codes::kUnsupported,
                                 QStringLiteral("the Biwa helper has no init file"), {}, 0};
    return reply;
}

struct SchemeRepl::Impl {
    QJSEngine engine;
    QJSValue evaluate;
    QString startError;
    bool ended = false;
};

SchemeRepl::SchemeRepl() : impl_(std::make_unique<Impl>()) {
    const QString program = runtimeProgram();
    if (program.isEmpty()) {
        impl_->startError = QStringLiteral("embedded Scheme runtime is missing");
        return;
    }
    const QJSValue runtime = impl_->engine.evaluate(program, QStringLiteral("zinc-scheme-runtime.js"));
    const QJSValue start = runtime.property(QStringLiteral("startRepl"));
    if (runtime.isError() || !start.isCallable()) {
        impl_->startError = QStringLiteral("Scheme runtime failed to start: %1").arg(runtime.toString());
        return;
    }
    const QJsonObject options{
        // In UTF-16 units, each at most 3 UTF-8 bytes.
        {QStringLiteral("outputLimit"), static_cast<int>(limits::kMaxReplOutputBytes / 3)},
        {QStringLiteral("valueLimit"), static_cast<int>(limits::kMaxReplValueBytes / 3)},
    };
    const QJSValue evaluate = start.call(
        {QJSValue(QString::fromUtf8(QJsonDocument(options).toJson(QJsonDocument::Compact)))});
    if (evaluate.isError() || !evaluate.isCallable()) {
        impl_->startError = QStringLiteral("Scheme REPL failed to start: %1").arg(evaluate.toString());
        return;
    }
    impl_->evaluate = evaluate;
}

SchemeRepl::~SchemeRepl() {
    impl_->evaluate = QJSValue();
}

bool SchemeRepl::isReady() const {
    return impl_->evaluate.isCallable();
}

QString SchemeRepl::startError() const {
    return impl_->startError;
}

bool SchemeRepl::isEnded() const {
    return impl_->ended;
}

ReplInitReply SchemeRepl::init(const ReplInitRequest& request, SchemeRunStats* stats) {
    ReplInitReply reply = runSchemeInit(request.path, stats);
    reply.id = request.id;
    return reply;
}

void setHostApiHooks(const HostApiHooks&) {}  // Biwa cells have no application API

int SchemeRepl::applicationApi() {
    return 0;
}

QStringList SchemeRepl::assistOps() {
    return {kAssistOpComplete, kAssistOpHover};
}

ReplAssistReply SchemeRepl::assist(const ReplAssistRequest& request) {
    ReplAssistReply reply;
    reply.kind = request.kind;
    reply.wire.id = request.id;
    const auto failed = [&reply](const QString& code, const QString& message) {
        reply.error = ExtensionError{code, message.left(256), {}, 0};
        return reply;
    };
    if (impl_->ended || !isReady()) {
        return failed(codes::kRuntimeUnavailable, QStringLiteral("the session is not available"));
    }
    if (!isValidOffset(request.source, request.cursor)) {
        return failed(codes::kBadRequest, QStringLiteral("cursor is not a valid offset"));
    }
    const TokenRange token = identifierAt(request.source, request.cursor, TokenSyntax::Scheme);
    const bool complete = request.kind == AssistKind::Complete;
    const QString text = complete ? request.source.mid(token.start, request.cursor - token.start)
                                  : request.source.mid(token.start, token.end - token.start);
    if (!complete && text.isEmpty()) {
        return reply;  // nothing under the pointer
    }
    const QJSValue assist = impl_->evaluate.property(QStringLiteral("assist"));
    if (!assist.isCallable()) {
        return failed(codes::kUnsupported, QStringLiteral("this runtime has no assist"));
    }
    const QJSValue result = assist.call({QJSValue(assistOpName(request.kind)), QJSValue(text),
                                         QJSValue(limits::kMaxLiveNames)});
    if (result.isError() || !result.isString()) {
        return failed(codes::kSchemeError, QStringLiteral("assist failed: %1").arg(result.toString()));
    }
    const QJsonObject object = QJsonDocument::fromJson(result.toString().toUtf8()).object();
    if (complete) {
        reply.wire.items = object.value(QStringLiteral("items"));
    } else {
        reply.wire.contents = object.value(QStringLiteral("contents"));
    }
    return reply;
}

ReplReply SchemeRepl::evaluate(const ReplRequest& request, SchemeRunStats* stats) {
    const auto failed = [&request](const QString& code, const QString& message) {
        ReplReply reply;
        reply.id = request.id;
        reply.error = ExtensionError{code, message.left(1024), {}, 0};
        return reply;
    };
    if (impl_->ended) {
        return failed(codes::kTimeout, QStringLiteral("the session ended after a timeout"));
    }
    if (!isReady()) {
        return failed(codes::kRuntimeUnavailable, impl_->startError);
    }

    QElapsedTimer timer;
    timer.start();
    Watchdog watchdog(impl_->engine, request.timeoutMs);
    const QJSValue result = impl_->evaluate.call({QJSValue(request.source)});
    watchdog.stop();
    if (stats) {
        stats->runMs = timer.elapsed();
        stats->timedOut = watchdog.fired();
    }

    if (watchdog.fired()) {
        impl_->ended = true;
        return failed(codes::kTimeout, QStringLiteral("evaluation did not finish within %1 ms")
                                           .arg(request.timeoutMs));
    }
    if (result.isError() || !result.isString()) {
        return failed(codes::kSchemeError,
                      QStringLiteral("Scheme runtime failed: %1").arg(result.toString()));
    }
    // The bootstrap's reply has the wire reply's shape minus protocol and id; parse it with the
    // same validation the app applies.
    QJsonParseError parseError;
    QJsonObject object = QJsonDocument::fromJson(result.toString().toUtf8(), &parseError).object();
    object.insert(QStringLiteral("protocol"), kProtocolVersion);
    object.insert(QStringLiteral("id"), static_cast<double>(request.id));
    auto parsed = parseReplReply(QJsonDocument(object).toJson(QJsonDocument::Compact));
    if (parsed.is_err()) {
        return failed(codes::kSchemeError, parsed.unwrap_err().message);
    }
    return std::move(parsed).unwrap();
}

}  // namespace zinc::extensions
