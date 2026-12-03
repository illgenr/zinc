#include "extensions/SchemeRuntime.hpp"

#include <QElapsedTimer>
#include <QFile>
#include <QJSEngine>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QObject>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace zinc::extensions {

namespace {

HostApiHooks g_apiHooks;
quint64 g_apiId = 0;

// Biwa's reader treats a carriage return as part of a symbol, so CRLF source (written on
// Windows or checked out with autocrlf) is normalised to LF before it is read.
QString normalizeLineEndings(QString source) {
    return source.replace(QStringLiteral("\r\n"), QStringLiteral("\n"))
        .replace(QLatin1Char('\r'), QLatin1Char('\n'));
}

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
    Watchdog(QJSEngine& engine, int timeoutMs, std::atomic<bool>* timedOut = nullptr)
        : thread_([this, &engine, timeoutMs, timedOut] {
              std::unique_lock lock(mutex_);
              if (timeoutMs <= limits::kUnlimitedTimeoutMs) {
                  cv_.wait(lock, [this] { return done_; });  // no deadline
                  return;
              }
              if (!cv_.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                                [this] { return done_; })) {
                  fired_ = true;
                  if (timedOut) {
                      timedOut->store(true, std::memory_order_release);
                  }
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

// Private C++ bridge passed only as a closure argument to run() and startRepl(), never exposed on
// the QJSEngine global object. Serializes one ReplApiRequest, polls for its reply while respecting
// the evaluation watchdog, and returns a compact JSON envelope {ok, result|error} to JS.
class BiwaApiBridge : public QObject {
    Q_OBJECT
public:
    BiwaApiBridge(QJSEngine* engine, std::atomic<bool>* timedOut)
        : engine_(engine), timedOut_(timedOut) {}

    Q_INVOKABLE QString apiExchange(const QString& method, const QString& paramsJson) {
        auto errJson = [](const QString& code, const QString& message) {
            const QJsonObject body{
                {QStringLiteral("ok"), false},
                {QStringLiteral("error"),
                 QJsonObject{{QStringLiteral("code"), code},
                             {QStringLiteral("message"), message}}},
            };
            return QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Compact));
        };
        if (!g_apiHooks.complete()) {
            return errJson(QStringLiteral("unsupported-operation"),
                           QStringLiteral("this helper has no application API"));
        }
        QJsonParseError parseError;
        const QJsonDocument params = QJsonDocument::fromJson(paramsJson.toUtf8(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !params.isObject()) {
            return errJson(QStringLiteral("invalid-arguments"),
                           QStringLiteral("the parameters are not a JSON object"));
        }
        const quint64 expectedId = ++g_apiId;
        const QByteArray payload =
            serializeReplApiRequest(ReplApiRequest{expectedId, method, params.object()});
        if (payload.size() > limits::kMaxReplApiFrameBytes) {
            return errJson(QStringLiteral("limit-exceeded"),
                           QStringLiteral("the request is larger than the frame limit"));
        }
        if (!g_apiHooks.send(payload)) {
            return errJson(QStringLiteral("workspace-unavailable"),
                           QStringLiteral("the application is not reachable"));
        }
        for (;;) {
            if ((timedOut_ && timedOut_->load(std::memory_order_acquire))
                || (engine_ && engine_->isInterrupted())) {
                return errJson(QStringLiteral("timeout"),
                               QStringLiteral("evaluation timed out while waiting for the application"));
            }
            const int ready = g_apiHooks.wait(5);
            if (ready < 0) {
                return errJson(QStringLiteral("workspace-unavailable"),
                               QStringLiteral("the application closed the connection"));
            }
            if (ready == 0) {
                continue;
            }
            QByteArray replyPayload;
            if (!g_apiHooks.receive(&replyPayload)) {
                return errJson(QStringLiteral("workspace-unavailable"),
                               QStringLiteral("the application closed the connection"));
            }
            const auto parsed = parseReplApiReply(replyPayload);
            if (parsed.is_err()) {
                return errJson(QStringLiteral("workspace-unavailable"),
                               QStringLiteral("the application closed the connection"));
            }
            const ReplApiReply reply = parsed.unwrap();
            if (reply.apiId != expectedId) {
                continue;  // an answer to an earlier call: nobody waits for it
            }
            QJsonObject body{{QStringLiteral("ok"), reply.ok}};
            body.insert(reply.ok ? QStringLiteral("result") : QStringLiteral("error"),
                        reply.ok ? reply.result : reply.error);
            return QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Compact));
        }
    }

private:
    QJSEngine* engine_ = nullptr;
    std::atomic<bool>* timedOut_ = nullptr;
};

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
    // timers), so the only JavaScript reachable is the ECMAScript built-ins. Declared after
    // timedOut and apiBridge so engine teardown finishes while both are still alive.
    std::atomic<bool> timedOut{false};
    std::unique_ptr<BiwaApiBridge> apiBridge;
    QJSEngine engine;
    Watchdog watchdog(engine, request.timeoutMs, &timedOut);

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

    QJSValue bridgeValue(QJSValue::NullValue);
    if (g_apiHooks.complete()) {
        apiBridge = std::make_unique<BiwaApiBridge>(&engine, &timedOut);
        QJSEngine::setObjectOwnership(apiBridge.get(), QJSEngine::CppOwnership);
        bridgeValue = engine.newQObject(apiBridge.get());
    }

    const QJsonObject runtimeRequest{
        {QStringLiteral("apiVersion"), kApiVersion},
        {QStringLiteral("capabilities"), QJsonArray::fromStringList(request.capabilities)},
        {QStringLiteral("input"), request.input},
        // In UTF-16 units, each at most 3 UTF-8 bytes.
        {QStringLiteral("logLimit"), static_cast<int>(limits::kMaxLogBytes / 3)},
    };
    const QJSValue reply = run.call({
        QJSValue(normalizeLineEndings(request.source)),
        QJSValue(request.entry),
        QJSValue(QString::fromUtf8(QJsonDocument(runtimeRequest).toJson(QJsonDocument::Compact))),
        bridgeValue,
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
    // Declared before engine so engine teardown finishes while bridge and timedOut are still alive.
    std::atomic<bool> timedOut{false};
    std::unique_ptr<BiwaApiBridge> apiBridge;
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
    QJSValue bridgeValue(QJSValue::NullValue);
    if (g_apiHooks.complete()) {
        impl_->apiBridge = std::make_unique<BiwaApiBridge>(&impl_->engine, &impl_->timedOut);
        QJSEngine::setObjectOwnership(impl_->apiBridge.get(), QJSEngine::CppOwnership);
        bridgeValue = impl_->engine.newQObject(impl_->apiBridge.get());
    }
    const QJSValue evaluate = start.call({
        QJSValue(QString::fromUtf8(QJsonDocument(options).toJson(QJsonDocument::Compact))),
        bridgeValue,
    });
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

void setHostApiHooks(const HostApiHooks& hooks) {
    g_apiHooks = hooks;
}

int SchemeRepl::applicationApi() {
    return g_apiHooks.complete() ? limits::kReplApiVersion : 0;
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
    impl_->timedOut.store(false, std::memory_order_release);
    Watchdog watchdog(impl_->engine, request.timeoutMs, &impl_->timedOut);
    const QJSValue result = impl_->evaluate.call({QJSValue(normalizeLineEndings(request.source))});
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

#include "SchemeRuntime.moc"
