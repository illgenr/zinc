// EXPERIMENTAL Gambit implementation of SchemeRuntime.hpp (plan/gambit-scheme.md, phase 1).
// Linked into zinc-extension-host-gambit only (-DZINC_GAMBIT_HELPER=ON); Biwa stays the default.
//
// EXPERIMENTAL (phase 2 prototype). Scheme code never reaches Gambit's `eval` or global
// environment: zinc_gambit_runtime.scm compiles it with its own restricted evaluator and
// gives it only an explicit allowlist of names. Gambit's own readers, ports and `##` names are
// not reachable from it. OS-level confinement of the helper is separate (host_main.cpp).
//
// Gambit has one runtime per process. The helper runs one command per process (one-shot) or one
// session per process (--repl), so the runtime is started once, lazily, and never restarted;
// a second SchemeRepl in the same process shares it (and its definitions). The Scheme side is
// src/extensions/gambit/zinc_gambit_runtime.scm; it returns plain string fields and this file
// builds the same JSON the Biwa bootstrap produces. Nothing is written to stdout: Scheme's
// current-output-port is captured into a capped buffer.

#include "extensions/HostSandbox.hpp"
#include "extensions/SchemeRuntime.hpp"

#include <QElapsedTimer>
#include <QtGlobal>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cstdint>

#define ___VERSION 409008
extern "C" {
#include "gambit.h"

extern ___mod_or_lnk ZINC_GAMBIT_RUNTIME_LINKER(___global_state);
// c-define'd in zinc_gambit_runtime.scm. Text crosses as UTF-8 (address, length) pairs, never
// as NUL-terminated strings, so NUL characters survive. Status: 0 ok, 1 error, 2 timeout.
int zinc_gambit_run_command(uint64_t source, int sourceLen, uint64_t entry, int entryLen,
                            uint64_t command, int commandLen, int read, int replace,
                            uint64_t selection, int selectionLen, int logLimit, int timeoutMs);
int zinc_gambit_repl_init(int valueLimit);
int zinc_gambit_repl_eval(uint64_t source, int sourceLen, int outputLimit, int timeoutMs);
int zinc_gambit_field_size(int index);
int zinc_gambit_field_copy(uint64_t destination);
}

namespace zinc::extensions {

namespace {

enum Field { Status = 0, Code, Message, Line, Kind, Text, Output, Truncated, Ended };
enum Status { Ok = 0, Failed = 1, TimedOut = 2 };

// Starts Gambit once per process and shuts it down at exit. Calling ___setup directly (not
// ___main) means GAMBOPT, command-line options and ~/.gambini are never read.
struct GambitProcess {
    bool ok = false;
    QString error;

    GambitProcess() {
        ___setup_params_struct params;
        ___setup_params_reset(&params);
        params.version = ___VERSION;
        params.linker = ZINC_GAMBIT_RUNTIME_LINKER;
        // Gambit's own heap ceiling, well below the address-space cap (RLIMIT_AS), so that
        // exhaustion is Gambit's catchable "Heap overflow" and not a failed allocation in the
        // collector or the reply code. The C++ side, Qt and the copying
        // collector's spare space need room too: the ceiling is half the cap (HostSandbox.hpp).
        params.max_heap = heapCeilingBytes(memoryLimitMb());
        const ___SCMOBJ code = ___setup(&params);
        if (code != ___FIX(___NO_ERR)) {
            error = QStringLiteral("Gambit runtime failed to start (code %1)")
                        .arg(static_cast<long long>(code));
            return;
        }
        ok = true;
    }
    ~GambitProcess() {
        if (ok) {
            ___cleanup();
        }
    }
    GambitProcess(const GambitProcess&) = delete;
    GambitProcess& operator=(const GambitProcess&) = delete;
};

const GambitProcess& gambit() {
    static const GambitProcess process;
    return process;
}

// A field as text. The Scheme side writes valid UTF-8 (invalid scalar values already replaced
// by U+FFFD); NUL characters are kept.
QString field(Field index) {
    const int size = zinc_gambit_field_size(index);
    if (size <= 0) {
        return {};
    }
    QByteArray bytes(size, Qt::Uninitialized);
    zinc_gambit_field_copy(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(bytes.data())));
    return QString::fromUtf8(bytes);
}

uint64_t address(const QByteArray& bytes) {
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(bytes.constData()));
}

// `text` cut to at most `maxBytes` of UTF-8 without splitting a character.
QString clampUtf8(const QString& text, qsizetype maxBytes, bool* cut) {
    qsizetype bytes = 0;
    qsizetype end = 0;
    while (end < text.size()) {
        const bool pair = text.at(end).isHighSurrogate() && end + 1 < text.size()
                          && text.at(end + 1).isLowSurrogate();
        const qsizetype units = pair ? 2 : 1;
        const qsizetype size = text.mid(end, units).toUtf8().size();
        if (bytes + size > maxBytes) {
            *cut = true;
            return text.left(end);
        }
        bytes += size;
        end += units;
    }
    return text;
}

QByteArray errorReply(const QString& code, const QString& message, const QString& file = {},
                      int line = 0, const QString& log = {}) {
    QJsonObject error{{QStringLiteral("code"), code},
                      {QStringLiteral("message"), message.left(1024)}};
    if (!file.isEmpty()) {
        error.insert(QStringLiteral("file"), file);
    }
    if (line > 0) {
        error.insert(QStringLiteral("line"), line);
    }
    QJsonObject reply{{QStringLiteral("protocol"), kProtocolVersion},
                      {QStringLiteral("ok"), false},
                      {QStringLiteral("error"), error}};
    if (!log.isEmpty()) {
        reply.insert(QStringLiteral("log"), log);
    }
    return QJsonDocument(reply).toJson(QJsonDocument::Compact);
}

}  // namespace

QString schemeRuntimeDescription() {
    return QStringLiteral("Gambit %1.%2.%3 (interpreted)")
        .arg(___VERSION / 100000)
        .arg((___VERSION / 1000) % 100)
        .arg(___VERSION % 1000);
}

QByteArray runSchemeRequest(const RunRequest& request, SchemeRunStats* stats) {
    SchemeRunStats localStats;
    SchemeRunStats& s = stats ? *stats : localStats;

    QElapsedTimer timer;
    timer.start();
    const GambitProcess& process = gambit();
    s.bootstrapMs = timer.restart();
    if (!process.ok) {
        return errorReply(codes::kRuntimeUnavailable, process.error);
    }

    const QByteArray source = request.source.toUtf8();
    const QByteArray entry = request.entry.toUtf8();
    const QString commandName = request.input.value(QStringLiteral("command")).toString();
    const QByteArray command = commandName.toUtf8();
    const QByteArray selection = request.input.value(QStringLiteral("selection")).toString().toUtf8();
    const int status = zinc_gambit_run_command(
        address(source), static_cast<int>(source.size()), address(entry),
        static_cast<int>(entry.size()), address(command), static_cast<int>(command.size()),
        request.capabilities.contains(kCapSelectionRead) ? 1 : 0,
        request.capabilities.contains(kCapSelectionReplace) ? 1 : 0, address(selection),
        static_cast<int>(selection.size()), static_cast<int>(limits::kMaxLogBytes),
        request.timeoutMs);
    s.runMs = timer.elapsed();

    bool cut = false;
    const QString log = clampUtf8(field(Output), limits::kMaxLogBytes, &cut);
    if (status == TimedOut) {
        s.timedOut = true;
        return errorReply(codes::kTimeout,
                          QStringLiteral("command did not finish within %1 ms")
                              .arg(request.timeoutMs),
                          {}, 0, log);
    }
    if (status != Ok) {
        return errorReply(field(Code), field(Message), request.entry, field(Line).toInt(), log);
    }
    QJsonObject reply{
        {QStringLiteral("protocol"), kProtocolVersion},
        {QStringLiteral("ok"), true},
        {QStringLiteral("result"), QJsonObject{{QStringLiteral("kind"), field(Kind)},
                                               {QStringLiteral("text"), field(Text)}}},
    };
    if (!log.isEmpty()) {
        reply.insert(QStringLiteral("log"), log);
    }
    return QJsonDocument(reply).toJson(QJsonDocument::Compact);
}

struct SchemeRepl::Impl {
    QString startError;
    bool ready = false;
    bool ended = false;
};

SchemeRepl::SchemeRepl() : impl_(std::make_unique<Impl>()) {
    const GambitProcess& process = gambit();
    if (!process.ok) {
        impl_->startError = process.error;
        return;
    }
    zinc_gambit_repl_init(static_cast<int>(limits::kMaxReplValueBytes));
    impl_->ready = true;
}

SchemeRepl::~SchemeRepl() = default;

bool SchemeRepl::isReady() const {
    return impl_->ready;
}

QString SchemeRepl::startError() const {
    return impl_->startError;
}

bool SchemeRepl::isEnded() const {
    return impl_->ended;
}

ReplReply SchemeRepl::evaluate(const ReplRequest& request, SchemeRunStats* stats) {
    const auto failed = [&request](const QString& code, const QString& message) {
        ReplReply reply;
        reply.id = request.id;
        reply.error = ExtensionError{code, message.left(1024), {}, 0};
        return reply;
    };
    if (impl_->ended) {
        return failed(codes::kTimeout, QStringLiteral("the session has ended"));
    }
    if (!impl_->ready) {
        return failed(codes::kRuntimeUnavailable, impl_->startError);
    }

    QElapsedTimer timer;
    timer.start();
    const QByteArray source = request.source.toUtf8();
    const int status = zinc_gambit_repl_eval(address(source), static_cast<int>(source.size()),
                                             static_cast<int>(limits::kMaxReplOutputBytes),
                                             request.timeoutMs);
    if (stats) {
        stats->runMs = timer.elapsed();
        stats->timedOut = status == TimedOut;
    }
    if (status == TimedOut) {
        impl_->ended = true;
        return failed(codes::kTimeout, QStringLiteral("evaluation did not finish within %1 ms")
                                           .arg(request.timeoutMs));
    }

    ReplReply reply;
    reply.id = request.id;
    bool cut = field(Truncated) == QLatin1String("1");
    reply.output = clampUtf8(field(Output), limits::kMaxReplOutputBytes, &cut);
    if (status == Failed) {
        QString message = field(Message);
        if (field(Ended) == QLatin1String("1")) {
            // The heap is (nearly) full: a session that goes on would fail again and again, and
            // its definitions may be what fills it. The helper exits after this reply.
            impl_->ended = true;
            message = message.left(900)
                      + QStringLiteral("\nout of memory: the session has ended and its definitions were lost");
        }
        reply.error = ExtensionError{field(Code), message.left(1024), {}, field(Line).toInt()};
    } else if (field(Kind) == QLatin1String("value")) {
        reply.value = clampUtf8(field(Text), limits::kMaxReplValueBytes, &cut);
    }
    reply.truncated = cut;
    return reply;
}

}  // namespace zinc::extensions
